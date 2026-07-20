# PuttReal Motor Controller Firmware — Technical Specification

> Scope: APM32F103CB single-channel closed-loop motor-control node firmware (`motor_control_apm32/`)
> Master: ESP32-C3 BLE/CAN gateway (`ble_esp32/`)
> **Document version: v1.3** ｜ Last updated: 2026-06-17 ｜ Code baseline: `d0dccff` (PR #28)
> Companion hardware specs: APM32 motor controller `APM32_Motor_Controller_HW_Spec_V1.2` (2026-05-27); ESP32-C3 master `BT_Controller_HW_Spec_V1.0`
> **Environment setup, building, flashing, OTA operation, and testing live in [`../README.md`](../README.md).** This document is the architecture / protocol reference only. Revision history: see Appendix A.

This is the combined technical reference for the whole firmware, covering both MCUs:

- **Part 1 — APM32F103CB slave firmware** (`motor_control_apm32/`): the motor node — closed-loop control, calibration, protection, CAN protocol, OTA. See §1–§12.
- **Part 2 — ESP32-C3 master/gateway firmware** (`ble_esp32/`): the BLE/UART ↔ CAN gateway — node-ID assignment, command dispatch, telemetry aggregation, OTA bridging, local UI. See §13–§21.

The two cooperate over a single **50 kbps CAN bus**: the ESP32 is the sole master; the APM32 slaves execute passively.

### System topology

```
  iOS / Web host
       │ BLE (NUS, "VeryFun BLE") + UART0 115200 8N1
       ▼
  ┌──────────────────────┐
  │  ESP32-C3 master/gw   │  Part 2
  │  (ble_esp32)         │
  └──────────┬───────────┘
             │ CAN 50 kbps (daisy chain)
   ┌─────────┼─────────┬─────────┐
   ▼         ▼         ▼         ▼
 APM32#1  APM32#2  APM32#3 … APM32#6   Part 1
 (motor)  (motor)  (motor)   (motor)
```

---

# Part 1 · APM32F103CB slave firmware

---

## 1. System overview

Each motor node is an **APM32F103CBT6** board driving a **worm-gear brushed-DC motor**, running closed-loop position control from an **MT6701 absolute magnetic encoder**, and communicating with the master / peer nodes over the **CAN bus (50 kbps)**.

- Several nodes (1–6) hang off one CAN bus in a daisy chain.
- The **ESP32-C3** is the sole master: a BLE/UART ↔ CAN gateway responsible for node-ID assignment, command broadcast, telemetry aggregation, and OTA firmware push.
- Firmware is two-stage: a **16 KB CAN bootloader** + a **111 KB application**, and the whole firmware is field-updatable over CAN.

### 1.1 Key specifications

| Item | Value | Source |
|------|-------|--------|
| MCU | APM32F103CBT6 (Cortex-M3 @ 72 MHz) | `README.md`, `system_apm32f10x.c` |
| Flash / RAM | 128 KB / 20 KB | `ota_layout.h` |
| CAN baud | 50 kbps | `board_driver.c`, `app_config.h` |
| Control period | 10 ms (`CONTROL_LOOP_MS`) | `app_config.h:44` |
| Encoder | MT6701, 14-bit absolute angle, software I²C | `board_config.h`, `sensor_mt6701.c` |
| PWM | TIM3_CH4, 5 kHz | `board_config.h:18` |
| Node-ID range | 1–6 (master-assigned) | `app_config.h:29-30` |
| Control algorithm | PD + trapezoidal velocity profile + velocity feed-forward | `motor_controller.c` |

---

## 2. Hardware & pin map

See the hardware spec `APM32_Motor_Controller_HW_Spec_V1.2` (internal label "version V1.2", 2026-05-27; PCBA `APM32_DRV8876_V1.2`). Firmware pin definitions are centralized in `app/Include/board_config.h`.

| Function | Device | MCU pins |
|----------|--------|----------|
| Motor driver (PH/EN) | DRV8876 | `EN`=PB1 (TIM3_CH4 PWM, 5 kHz), `PH`=PB0, `nSLEEP`=PA7, `nFAULT`=PA6 |
| Current sense | DRV8876 IPROPI → R8 (2.2 kΩ), R7 (33 Ω) RC filter | PA3 / ADC1_IN3 |
| Angle feedback | MT6701 (hardware I²C2) | `SCL`=PB10, `SDA`=PB11 |
| CAN | SIT65HVD230 transceiver | `RX`=PA11, `TX`=PA12 |
| Status LED | — | PB2 |
| Debug UART1 | WCH USB-UART | `TX`=PA9, `RX`=PA10 @ 115200 8N1 |

Current conversion (`board_config.h:23-26`): IPROPI gain 1000 µA/A, sense resistor 2.2 kΩ, ADC full scale 4095 = 3300 mV.

> **Note:** in `board_config.h` the `BOARD_PWM_EN_PIN` / `BOARD_PWM_PH_PIN` / `BOARD_I2C_*` macros use `GPIO_PIN_x` constants; the port (GPIOA/GPIOB) is bound in the init code in `board_driver.c`. When changing a pin, change it in both places.

---

## 3. Memory layout (128 KB Flash / 20 KB RAM)

The Flash partitioning is the single source of truth shared by bootloader, application, and host tooling, defined in `common/ota_layout.h`:

```
0x08000000 ┌──────────────────────────┐
           │  Bootloader   16 KB       │  apm32f103xb_boot.ld
0x08004000 ├──────────────────────────┤
           │  Application  111 KB      │  apm32f103xb_app.ld (OTA target region)
           │  (0x1BC00 = 113664 B)     │
0x0801FC00 ├──────────────────────────┤
           │  Calibration  1 KB        │  CRC32-protected, never erased on update
0x08020000 └──────────────────────────┘
```

Key `ota_layout.h` macros:

```c
#define OTA_FLASH_BASE    0x08000000UL
#define OTA_BOOT_SIZE     0x00004000UL   /* 16 KB */
#define OTA_APP_BASE      0x08004000UL
#define OTA_CALIB_BASE    0x0801FC00UL   /* last 1 KB */
#define OTA_APP_END       OTA_CALIB_BASE
#define OTA_APP_CAPACITY  (OTA_APP_END - OTA_APP_BASE)  /* 0x1BC00 = 111 KB */
#define OTA_FLASH_PAGE    0x00000400UL   /* 1 KB page */
#define OTA_BKP_MAGIC     0xB007u        /* app→bootloader soft-reset flag, stored in BKP_DR1 */
```

### 3.1 Linker scripts

| Scenario | Linker script | Flash range |
|----------|---------------|-------------|
| App (`WITH_BOOTLOADER=ON`, default) | `apm32f103xb_app.ld` | from 0x08004000, 111 KB |
| App (standalone, no bootloader) | `apm32f103xb_flash.ld` | from 0x08000000, 128 KB |
| Bootloader | `apm32f103xb_boot.ld` | from 0x08000000, 16 KB |

When `WITH_BOOTLOADER=ON`, `system_apm32f10x.c` relocates the interrupt vector table (VTOR) to `0x08004000`.

### 3.2 Chip unique ID & backup registers

- **96-bit chip UID**: `0x1FFFF7E8 / 0x1FFFF7EC / 0x1FFFF7F0`; `node_id.c` XOR-folds the three words into 32 bits, used during enumeration to tell the two boards apart.
- **Backup registers BKP_DR**: survive a `SYSRESETREQ` soft reset (not a power loss). `BKP_DR1` holding `0xB007` means "app requests to stay in the bootloader"; the app also writes its enumerated node id into `BKP_DR2` before rebooting into the bootloader (see §11.3).

---

## 4. Source structure

Application source is under `motor_control_apm32/app/Source/`, headers in `app/Include/`.

| File | Responsibility |
|------|----------------|
| `main.c` | Startup init, main control loop, calibration state machine, CAN command dispatch, UART debug output |
| `motor_controller.c` | PI closed loop (smooth, single-stage), net-progress stall detection, arrival decision, fault handling |
| `can_service.c` | CAN protocol parsing, master-driven node enumeration (POLL/OFFER/ACK/ASSIGN), frame dispatch and feedback |
| `sensor_mt6701.c` | MT6701 hardware I²C2 driver, raw-angle → calibrated-angle mapping, read-error counting |
| `board_driver.c` | GPIO/PWM(TIM3_CH4)/CAN(50 kbps) peripheral init, motor phase and duty control |
| `adc_service.c` | ADC1 IPROPI current sampling, raw → mA conversion |
| `calib_storage.c` | Calibration data Flash read/write (0x0801FC00), CRC32 check |
| `control_protection.c` | Overcurrent (≥1.0 A / 200 ms) and current-stall (≥0.8 A + no net shaft progress / 500 ms) detection; a 300 ms re-trigger grace after each motion command |
| `bootloader_update.c` | Running app receives and flashes the 16 KB boot region over CAN (CONFIG ext_cmd=0xB2) |
| `node_id.c` | Reads chip UID, holds the master-assigned RAM node id (re-enumerated on every power-on) |
| `system_state.c` | Global state machine (STOPPED/RUNNING/FAULT), uptime |
| `system_tick.c` | 1 ms SysTick for timeouts/debounce/report timing |
| `sensor_error.c` | MT6701 read-error counting and health-threshold reporting |
| `system_apm32f10x.c` | Clock config (HSE 8 MHz → PLL 72 MHz) + VTOR relocation |
| `test_shell.c` | Optional UART command shell (`-DBUILD_TEST_FIRMWARE=ON`, for HIL testing) |
| `crc32.c` | CRC32 (poly 0xEDB88320), shared by calibration and OTA |
| `apm32f10x_int.c` / `syscalls.c` | Interrupt stubs / libc stubs |

The shared OTA protocol (HAL-independent, shared by bootloader / app / host tests) lives in `common/`: `ota_protocol.{c,h}`, `ota_layout.h`.

---

## 5. CAN bus protocol (50 kbps)

### 5.1 Baud-rate configuration

50 kbps is derived from PCLK1 = 36 MHz (`board_driver.c`):

```c
/* 50 kbps: 36e6 / (45 * (1 + 13 + 2)) = 50000 */
canCfg.prescaler     = 45U;
canCfg.timeSegment1  = CAN_TIME_SEGMENT1_13;
canCfg.timeSegment2  = CAN_TIME_SEGMENT2_2;
canCfg.syncJumpWidth = CAN_SJW_1;
```

> 50 kbps matches the ESP32 master/network (`TWAI_TIMING_CONFIG_50KBITS`). The "500 kbps default" in the hardware spec is a capability note, not the firmware setting.

### 5.2 CAN identifier allocation

| CAN ID | Direction | Purpose |
|--------|-----------|---------|
| `0x000` (`MASTER_CAN_ID`) | master → bus | Motor command frames (all slaves parse) |
| `0x001`–`0x006` | slave → master | Status/position/current feedback (by node id) |
| `0x100 + node_id` | slave → master | Event frames (calibration result/limit/fault) |
| `0x7E0` (`ENUM_OFFER`) | master → bus | Offer an id to an UNSET node: `data[0]`=offered id |
| `0x7E1` (`ENUM_ACK`) | slave → master | Reply: `[0]`=id `[1..4]`=uid32 |
| `0x7E2` (`ENUM_ASSIGN`) | master → bus | Conflict relocation: `[0]`=id `[1..4]`=target uid32 |
| `0x7E3` (`ENUM_POLL`) | master → bus | Roll call (no payload) |
| `0x7DD` (`OTA_CAN_ID_REQ`) | master → bootloader | OTA firmware downstream |
| `0x7DE` (`OTA_CAN_ID_RESP`) | bootloader → master | OTA reply upstream |

### 5.3 Command frame structure

`CanCommandFrame_t` in `can_service.h`:

```c
typedef struct {
    uint8_t  base_mode;        /* 0x00=QUERY 0x01=CONTROL 0x02=CONFIG 0x03=ESTOP */
    uint8_t  sub_mode;         /* 0=SPEED 1=POSITION 2=TIMED */
    uint8_t  target_id;        /* 0x00=broadcast, 0x01–0x06=single node */
    float    target_angle;     /* target angle, degrees */
    int16_t  value;            /* speed (PWM 0–10000) or time (ms) */
    uint16_t config_pwm;       /* minimum-PWM threshold */
    uint8_t  config_ext_cmd;   /* extended command, see below */
    uint8_t  config_timeout_s;
    uint8_t  config_report_s;
} CanCommandFrame_t;
```

**Base modes** (`app_config.h:90-93`): `CAN_CMD_QUERY=0x00`, `CAN_CMD_CONTROL=0x01`, `CAN_CMD_CONFIG=0x02`, `CAN_CMD_ESTOP=0x03`.

**Sub-modes** (`app_config.h:153-155`): `SUB_MODE_SPEED=0` (open-loop PWM), `SUB_MODE_POSITION=1` (closed-loop position), `SUB_MODE_TIMED=2` (time-constrained arrival).

**CONFIG extended commands** (`config_ext_cmd` field):

| Macro | Value | Meaning |
|-------|-------|---------|
| `CAN_CONFIG_CMD_CALIBRATE` | `0xA5` | Trigger an end-to-end calibration sweep |
| `CAN_EVENT_CMD_CALIBRATION_RESULT` | `0xA6` | (event) calibration-result report |
| `CAN_EVENT_CMD_CALIBRATION_LIMIT` | `0xA7` | (event) limit report |
| `CAN_CONFIG_CMD_REBOOT_BOOTLOADER` | `0xB0` | Set the BKP flag then soft-reset into the bootloader (update the app region) |
| `CAN_CONFIG_CMD_UPDATE_BOOTLOADER` | `0xB2` | Put the running app into "receive a new bootloader" mode (update the boot region) |

> `0xB1` (old `RESET_NODE_ID`) is deprecated/reserved: the node id is no longer stored in Flash and is re-enumerated on every power-on, so reordering the chain just needs a power cycle.

---

## 6. Node-ID enumeration (master-driven)

> ⚠️ `app_config.h` is authoritative. The README's "self-assign by power-on order and persist to Flash" description is the **old scheme**, replaced by the master-driven scheme (see git log `1d25a70 feat: use master-driven ID assignment scheme`).

Mechanism (`app_config.h:11-35`, `can_service.c`):

- A slave powers up in the **UNSET (0)** state, **does not respond to motor commands**, and keeps its id in RAM only.
- The slave starts a boot-age counter early in `main()` and **re-latches it at every `ENUM_POLL`** it hears (POLL is a broadcast, so all boards latch simultaneously); the latched age rides in `ENUM_ACK[5..7]` (LE24 ms) and gives the master the physical power-on order of the PMOS cascade (see §19).
- The master broadcasts **`ENUM_POLL` (0x7E3)** to roll-call → assigned slaves reply **`ENUM_ACK`(id, uid, boot age)**.
- The master broadcasts **`ENUM_OFFER` (0x7E0, data[0]=id)** → an UNSET slave provisionally takes that id and ACKs.
- On an id collision, the master broadcasts **`ENUM_ASSIGN` (0x7E2, [0]=new id, [1..4]=target uid32)** to relocate it directionally.
- **Back-off**: on receiving POLL/OFFER a slave waits `(uid XOR s_ackSeq) % NODE_ID_ENUM_ACK_SPREAD_MS` (a 48 ms window) before replying, staggering bus collisions; residual collisions are resolved by the master with ASSIGN.

Id **assignment** works without power-on order (robust to soft resets, e.g. OTA, that bypass the PMOS power-on cascade); the id **ordering** uses the boot-age latch so ids 1–6 follow the physical cascade position. Once the roster locks, a soft-rebooted board keeps its id (matched by UID). `ENUM_ACK` carries the 32-bit chip UID so the master can tell two boards apart. Hardware-validated: a clean 1–6 enumeration (after fixing the ACK back-off hash).

Bootloader fallback: if the app never ran (e.g. a recovery scenario), the bootloader defaults to `MY_MOTOR_ID`(1); a broadcast OTA (node=0xFF) still reaches it.

---

## 7. MT6701 magnetic encoder

An absolute magnetic encoder, 14-bit angle (0–16383 counts = 0–360°), read over the **hardware I²C2** peripheral (`sensor_mt6701.c`).

**Register/address** (`board_config.h:20-22`): 7-bit address `0x06`, angle high byte `0x03` (bits13:6), low byte `0x04` (bits5:0). Pins `SDA`=PB10, `SCL`=PB11 (open-drain, pulled up on the board).

**Read sequence**: START → write address(0x06,W) → write angle register → STOP → START → read 2 bytes → STOP; raw angle = `(ANGLE_H<<8)|ANGLE_L` shifted to the 14-bit value.

**Angle mapping**: calibration stores `raw_at_min_deg` / `raw_at_max_deg`; linear interpolation maps raw counts into the operating window. On a read failure the error count increments; above `SENSOR_ERROR_THRESHOLD=3` (`app_config.h:87`) it reports `MOTOR_STATUS_SENSOR_ERROR`.

### 7.1 Angle window (`app_config.h:50-58`)

The angle range is **runtime, calibration-derived**: a limit sweep maps the raw
end stops to `[0, measured span]` (the MT6701 sits on the output shaft, so
mapped degrees are true physical degrees), and the range is read via
`Mt6701CalibMinDeg()` / `Mt6701CalibMaxDeg()`. The motion-control command clamp
is that range shrunk by the fixed safety margins, so the max operating angle
automatically follows each unit's calibrated maximum. CAN `pos_raw` (0–65535)
is normalized over the calibrated range, i.e. full scale = full calibrated
travel on every unit.

```
ANGLE_CALIB_MIN_DEG = 0.0°      pre-calibration fallback lower bound
ANGLE_CALIB_MAX_DEG = 75.0°     pre-calibration fallback upper bound
ANGLE_LIMIT_MARGIN_REV_DEG = 1.5°   reverse safety margin
ANGLE_LIMIT_MARGIN_FWD_DEG = 3.5°   forward safety margin
→ operating window = [calib_min + 1.5°, calib_max − 3.5°]
  (≈ 1.5°–71.5° only before a calibration exists, i.e. with the 75° fallback)
```

---

## 8. Motor control

### 8.1 Control modes

- **SUB_MODE_SPEED**: open-loop PWM.
- **SUB_MODE_POSITION**: PI closed loop to a target angle.
- **SUB_MODE_TIMED**: (reserved; the master only ever emits POSITION) drives to the target angle via the same PI loop.

### 8.2 Smooth PI position controller

`motor_controller.c` output:

```c
integral += error * dt;                         // error = target_angle - now_angle
i_term = clamp(ki * integral, -min_pwm, +min_pwm);   // anti-windup
output = clamp(kp * error + i_term, -set_speed, +set_speed);
```

There is **no trajectory profile, no startup kick/ramp and no minimum-PWM floor** — those produced the old two-stage, flickering motion. The proportional term sets the bulk approach speed; the integral winds up to counter static friction, so the shaft accelerates from rest and settles on target in one continuous move. The integral **term** is clamped to ±`min_pwm` (the per-node static-friction estimate): at the target it just balances friction, so there is no overshoot kick, and elsewhere it never dominates the proportional term.

Parameters (`app_config.h`):

| Parameter | Default | Note |
|-----------|---------|------|
| `PI_KP_DEFAULT` | 500.0 | Proportional gain (bulk approach speed) |
| `PI_KI_DEFAULT` | 7000.0 | Integral gain (friction break-away + steady-state null) |
| `DEFAULT_MIN_PWM` | 3500 | Static-friction estimate; bounds the integral term (anti-windup). Configurable per node via the CONFIG frame. |
| `POSITION_TOLERANCE` | 1.5° | Off-target band that arms stall detection |
| `POSITION_ARRIVE_DEADBAND` | 0.3° | Arrival deadband |
| `ARRIVE_SPEED_THRESH` | 0.1°/cycle | "Nearly stopped" gate for latching ARRIVED |

> Bench-tune `Kp`/`Ki` to the mechanism: raise `Kp` if the approach is too slow, raise `Ki` if the final settle onto target is too soft, and set `min_pwm` (per node) to the PWM that just overcomes that unit's static friction.

**Startup grace (`STARTUP_PHASE_MS=200 ms`)** — a new target sets `is_startup_phase` for up to 200 ms (cleared early once the shaft clearly moves). It **only suppresses stall/current-protection** while the integral builds the initial break-away torque; it does **not** shape the PWM, so motion stays continuous (see §9.2).

### 8.3 PWM generation

`board_driver.c`: TIM3_CH4 (PB1), 5 kHz (`BOARD_PWM_FREQUENCY_HZ`). `PH`(PB0) is the direction bit; the duty cycle is mapped to the timer count via `pwm / PWM_SPEED_LIMIT(10000)`.

---

## 9. Protection

### 9.1 Net-progress stall detection (primary protection)

`motor_controller.c`. **Changed from a "per-cycle speed gate" to "net-progress accumulation"**: the old logic compared the per-cycle angle change `|now - last|` against a speed threshold, which false-tripped on legitimately slow motion (e.g. breaking static friction off a calibration end stop). The new logic tracks **net progress** relative to an anchor — as long as the shaft accumulates `STALL_PROGRESS_DEG` within `STALL_DETECT_CYCLES`, the anchor is reset and the count cleared; only sustained lack of progress is judged a stall.

| Parameter | Value | Note |
|-----------|-------|------|
| `STALL_DETECT_CYCLES` | 300 (×10 ms = 3 s) | Net-progress detection window (cycles) |
| `STALL_DETECT_CYCLES_STARTUP` | 450 (4.5 s) | Startup-phase window (cycles) |
| `STALL_PROGRESS_DEG` | 0.5° | Minimum net progress that must accumulate within the window |

Decision (accumulated only outside the startup phase and while `|position error| > POSITION_TOLERANCE`): net progress from the anchor `|now - anchor| ≥ STALL_PROGRESS_DEG` → reset anchor, clear count; otherwise the count increments, and above `STALL_DETECT_CYCLES` it latches `MOTOR_FAULT_STALL`. The controller struct adds `stall_anchor_angle` to hold the anchor angle; a new target, fault clear, and arrival all reset the anchor.

> The old macros `STALL_SPEED_THRESH` / `STALL_SPEED_THRESH_STARTUP` are still defined in `app_config.h` but are no longer used by the new logic.

### 9.2 Current-based protection (coarse backstop)

`control_protection.c` (`app_config.h:135-151`):

- Overcurrent: ≥ `OVERCURRENT_LIMIT_MA`(1000 mA) for `OVERCURRENT_TRIP_MS`(200 ms).
- Current stall: ≥ `STALL_CURRENT_LIMIT_MA`(800 mA) **and no net shaft progress**, for `STALL_CURRENT_TRIP_MS`(500 ms).
- Active only **outside calibration and outside the startup grace** (the motor draws near-stall break-away current while the PI integral winds up from rest; `main.c` only re-anchors, never accumulates, during the startup grace).

The current stall also moved from a "per-cycle whole-degree compare" to **centi-degree net-progress** tracking: the angle is passed in centi-degrees (×100), and the shaft must accumulate `STALL_CURRENT_PROGRESS_CENTIDEG=20` (0.20°, ≈0.4°/s floor, above the MT6701 jitter of ~0.04°) to reset the anchor; otherwise it accumulates to `STALL_CURRENT_TRIP_MS` and is judged stalled.

**Per-command re-trigger grace** (`ControlProtectionOnMotionCommand`): every motion command clears the current-stall window accumulated against the previous command and grants a `STALL_RECOVERY_GRACE_MS=300 ms` anchored grace — a motor restarting from standstill (typically right after a stall fault was cleared by a new command) draws near-stall current while breaking static friction, and the grace prevents an immediate re-trip on the stale window (the "a stalled node never accepts a new command" failure). The reset fires **only for motion frames**; QUERY/ESTOP/CONFIG frames do not trigger it, and overcurrent (a hard electrical limit) is unaffected.

> **Hardware finding (2026-06)**: on this worm motor the running/accelerating current peak (<0.8 A) overlaps the stall current (~0.7–0.8 A), so **no** current threshold can both trip on a true stall and stay clear of normal motion. Therefore **net-progress stall is the primary protection**, and the current limits are kept at the HW Spec V1.2 values (overcurrent 1.0 A, stall 0.8 A / 500 ms) as a coarse overcurrent backstop only.

### 9.3 Status & fault codes

| Status code (`app_config.h:113-117`) | Value | Fault code (`:119-123`) | Value |
|------|-------|------|-------|
| `MOTOR_STATUS_IDLE` | 0 | `MOTOR_FAULT_NONE` | 0 |
| `MOTOR_STATUS_RUNNING` | 1 | `MOTOR_FAULT_STALL` | 1 |
| `MOTOR_STATUS_ARRIVED` | 2 | `MOTOR_FAULT_TIMEOUT` | 2 |
| `MOTOR_STATUS_ERROR` | 3 | `MOTOR_FAULT_SENSOR` | 3 |
| `MOTOR_STATUS_SENSOR_ERROR` | 4 | `MOTOR_FAULT_OVERCURRENT` | 4 |

Faults latch and are reported over CAN; recovery needs an e-stop / fault clear.

---

## 10. Auto-calibration

An end-to-end mechanical-limit sweep establishes the raw-encoder-angle → operating-window mapping, persisted to the last 1 KB of Flash (CRC-checked). Triggers: at boot if no valid calibration is stored; or at any time over CAN via `CONFIG ext_cmd=0xA5` (broadcastable with `target_id=0` to recalibrate every node at once). The ESP32 master issues this on a `CALIB` / `{"action":"calibrate"}` host command and forwards each node's limit/result event frames as JSON.

### 10.1 Calibration state machine (`main.c`, parameters in `app_config.h:60-63`)

```
IDLE
 └─(0xA5 / UART CALIB)→ e-stop + clear angle map → FORWARD_SETTLE (pwm=3000)
      FORWARD_SETTLE   drive forward, settle CALIBRATION_SETTLE_CYCLES=30 cycles (300 ms)
      FORWARD_SEARCH   keep forward, encoder stable CALIBRATION_STABLE_CYCLES=80 cycles (800 ms)
                       → record raw_at_max_deg
      REVERSE_SETTLE   reverse, settle 30 cycles
      REVERSE_SEARCH   keep reverse, stable → record raw_at_min_deg
      DONE             compute span → store Flash @0x0801FC00 → send 0xA6 result event → IDLE
      (timeout/error)  CalibrationFail → IDLE → send error event
```

Stability criterion: raw-count change < `CALIBRATION_RAW_STABLE_THRESHOLD=2` counts; timeout cap `CALIBRATION_MAX_CYCLES=1200` cycles.

### 10.2 Calibration storage

The `calib_storage.h` struct is stored at `0x0801FC00`, holding `raw_at_min_deg`/`raw_at_max_deg`/`mapped_min_deg`/`mapped_max_deg` + CRC32 (poly 0xEDB88320). The page is never erased during an app/bootloader update; a CRC failure forces recalibration on the next boot.

> **Direction anchoring (not raw-value anchoring)**: the reverse end stop (reached by −PWM) always maps to angle 0 (height 0), and the forward end stop (reached by +PWM) always maps to the max (height 254). `Mt6701SetAngleMap` carries the **signed** raw span, so whether the encoder/magnet were assembled with `forward_raw > reverse_raw` or the reverse, "increasing height" always corresponds to the same physical direction (rotor outward). Both raw orderings are covered by host unit tests.

---

## 11. Firmware update (OTA over CAN)

APM32 slave applications — and the bootloader itself — are field-updatable **over the CAN bus**, driven from the ESP32-C3 master's UART; no SWD probe is needed once the bootloader is installed. This section is the architecture / wire-protocol reference. The **operator runbook** (flashing one board or the whole bus) lives in the README.

> **Status / validation**: the protocol state machine is covered by host unit tests (`tests/host/motor`, including a 16 KB boot-region backend). The bootloader (5.7 KB / 16 KB) and relinked app (18 KB / 111 KB) build and fit. The **app-region** CAN update (phase A) is hardware-validated on all 6 nodes. The **bootloader update over CAN** (phase B / `OTABL`) is **new and NOT yet hardware-validated** — validate phase B on a sacrificial board with stable power and an SWD probe attached before relying on it.

### 11.1 Flash layout & components

| Region | Address | Size | Contents |
|--------|---------|------|----------|
| Bootloader | `0x08000000` | 16 KB | CAN receiver; updatable over CAN by the app (phase B) |
| Application | `0x08004000` | 111 KB | the image transferred over CAN |
| Calibration | `0x0801FC00` | 1 KB | MT6701 map, **preserved** across updates |

Both code regions are field-updatable over CAN; only the very first install (or a brick recovery) needs SWD — a blank chip has nothing running to receive CAN frames. Single source of truth: `common/ota_layout.h`.

| Piece | Path | Role |
|-------|------|------|
| Protocol state machine | `common/ota_protocol.{c,h}` | Pure-C, HAL-independent receive logic + CRC32; shared by bootloader, app-side bootloader updater, and host tests |
| Bootloader | `motor_control_apm32/bootloader/` | Wires the protocol to FMC flash + CAN; decides app-vs-update at boot; writes the **app** region |
| App hooks | `motor_control_apm32/app` (`WITH_BOOTLOADER`) | Linked at `0x08004000`, sets `VTOR`, handles the reboot-to-bootloader CAN command (and hands its enumerated node id to the bootloader in `BKP_DR2`) |
| App-side bootloader updater | `app/Source/bootloader_update.c` | The same protocol state machine with a backend pointed at the **boot** region; entered by CONFIG `0xB2`, writes `0x08000000` |
| Master bridge | `ble_esp32/main/app/ota.c` | XMODEM-1K over UART → CAN OTA frames |
| Host tool | `motor_control_apm32/tools/ota_flash.py` | Sends the header + XMODEM-1K image to the master |

### 11.2 Boot decision (`bl_main.c`)

On reset the bootloader:

1. Reads **BKP_DR1**. If it holds `0xB007` (the app requested an update), it clears the flag and stays in the bootloader waiting for a transfer. BKP survives the soft reset, so the trigger is reliable.
2. Else checks the app's reset vector (`0x08004000`: initial SP in RAM, reset PC in the app region with the Thumb bit set). If **invalid** (e.g. a half-finished update) it stays in the bootloader — a bad image always comes back here for recovery.
3. Else listens ~300 ms for any OTA frame (lets a master force recovery on a healthy node), then **jumps to the app** if none arrives.

A fast LED blink (PB2, ~5 Hz) indicates the bootloader is running/waiting.

### 11.3 CAN wire protocol (`common/ota_protocol.h`)

Requests (master→slave) on standard id **`0x7DD`**; responses on **`0x7DE`** — well clear of the motor protocol. CRC-32 = poly `0xEDB88320` (same as calibration storage). The host→master leg is XMODEM-1K over UART; the master bridges it to CAN frames.

```c
#define OTA_OP_START 0xA0   /* [1]=node [2..5]=size LE32 */
#define OTA_OP_DATA  0xA1   /* [1]=seq8 [2..7]=≤6 data bytes */
#define OTA_OP_END   0xA2   /* [1..4]=crc32 LE32 */
#define OTA_OP_GO    0xA3   /* commit and jump */
#define OTA_OP_PING  0xA4   /* [1]=node */
#define OTA_ST_ACK   0x50   /* [1]=op [2]=next_seq */
#define OTA_ST_NAK   0x51   /* [1]=op [2]=err [3]=expected_seq */
#define OTA_ST_PONG  0x52   /* [1]=node [2]=ver [3]=state */
#define OTA_ST_DONE  0x53   /* transfer succeeded */
```

- **Stop-and-wait**: the master sends one DATA frame and waits for its ACK before the next.
- **8-bit rolling sequence**: a dropped frame → timeout → resend; a duplicate (lost ACK) is re-ACKed without re-writing flash.
- **CRC32**: whole-image check at END (poly 0xEDB88320); a mismatch forces a fresh START (re-erase) before any retry.
- The Flash backend erases by 1 KB page and programs 32-bit-word-aligned (`FMC_ErasePage` / `FMC_ProgramWord`, bracketed by `FMC_Unlock`/`Lock`); a partial final word is padded with `0xFF`.
- Only one node updates at a time: START is addressed to a specific node id, so other powered nodes ignore the session and avoid ACK collisions.

The bootloader knows its own node id because the app writes its runtime-enumerated id into `BKP_DR2` just before rebooting into the bootloader (the id is no longer kept in Flash). A board whose app never ran has no id in `BKP_DR2` and falls back to `MY_MOTOR_ID`; a broadcast OTA (`node = 0xFF`) still reaches it.

### 11.4 Updating the whole firmware (bootloader + app)

The bootloader cannot rewrite itself — a chip cannot erase the pages it is executing from. So updating the **entire** firmware over CAN is done in two phases, each with a writer that never touches its own region:

| Phase | Writer | Writes | Entered by | Host header |
|-------|--------|--------|-----------|-------------|
| **A (app)** | bootloader | app region `0x08004000` (111 KB) | reboot into bootloader (CONFIG `0xB0`) | `OTA,<node>,<size>,<crc>` |
| **B (bootloader)** | running app | boot region `0x08000000` (16 KB) | app bootloader-receive mode (CONFIG `0xB2`) → `bootloader_update.c` | `OTABL,<node>,<size>,<crc>` |

Phase B reuses the exact same `ota_protocol.c` state machine and the same `0x7DD`/`0x7DE` ids — only the flash backend differs (it targets the 16 KB boot region, capacity-checked at START). The running app already knows its enumerated node id, so per-node targeting works without the `BKP_DR2` hand-off the bootloader needs. The calibration page is preserved throughout. The operator tooling always flashes the **app first** (a safe state) before the bootloader.

> **⚠️ Brick risk — phase B only.** From the moment phase B's START erases the boot region until the new image is verified and committed, the node has no valid bootloader; a power loss in that ~seconds window leaves the reset vector erased → HardFault on next reset → **SWD recovery only**. Built-in mitigations: the app is the writer (a *failed transfer* leaves the node running the app and the master can retry — only physical power loss bricks it), the new boot vector is sanity-checked before the reset, and an oversize image is rejected at START. Operationally: keep power stable during phase B, send only a known-good bootloader `.bin`, and do not power-cycle a node whose phase B was interrupted until it has been re-flashed.

### 11.5 Recovery

- A node with an invalid/half-written app **stays in the bootloader** and keeps answering PING, so re-running the app update recovers it — no SWD.
- A **failed phase-B transfer** that did not lose power leaves the node running its app, so re-running the bootloader step recovers it over CAN. Only a power loss *during* the boot-region write needs SWD.
- If the bootloader is lost (corrupted, or power lost mid-phase-B), reinstall over SWD with `tools/flash_bootloader_and_app.command`.
- The 1 KB calibration page is never erased by an update, so calibration survives.

> Known bench issue: a reproducible "block 8" OTA wall on the bench rig (host ACK timeout has been raised to 3 s, UART ring buffer enlarged to 4 KB; re-test pending). On the bench, flash slaves over SWD rather than OTA.

---

## 12. Main program flow

### 12.1 Startup sequence (`main.c`)

```
SystemClockConfig()   HSE 8 MHz → PLL 72 MHz
NodeIdInit()          read chip UID, state=UNSET
BoardGpioInit()       motor/CAN/I²C/LED/UART pins
BoardCanInit()        CAN 50 kbps, filter master commands + enum frames
BoardPwmInit()        TIM3_CH4 @ 5 kHz
Mt6701Init()          software I²C init
CalibStorageLoad()    load angle map from Flash (or mark invalid)
motor_ctrl_init()     set PD gains, clear faults
SystemStateSet(STOPPED)
```

### 12.2 Main control loop (10 ms period)

```
1. CanServicePoll()                       handle enumeration replies
2. while CanServiceReceiveCommand(&cmd)    drain RX FIFO
       ProcessCanCommand(&cmd)             dispatch QUERY/CONTROL/CONFIG/ESTOP
3. nowAngle = motor_ctrl_get_angle()       read MT6701, update read-error count
4. if calibrating: CalibrationUpdate()     advance calibration state machine
5. ControlProtectionUpdate(curMa, angleCenti)  overcurrent/current-stall (outside calib & startup; angle in centi-deg ×100)
6. if fault: motor_ctrl_force_fault()
7. motor_ctrl_update(&s_motor, nowAngle)   PI closed loop + net-progress stall + arrival decision
8. if state changed: CanServiceSendFeedback()  feed back to master
9. report timer hits report_ms → CanServiceSendFeedback()
```

Timing constants: `CONTROL_LOOP_MS=10`, `DEFAULT_REPORT_MS=1000`, `DEFAULT_TIMEOUT_MS=6000` (`app_config.h:44-46`).

> Build, flash, and HIL-test instructions for this firmware are in the [README](../README.md).

---

# Part 2 · ESP32-C3 master/gateway firmware

> Scope: ESP32-C3 BLE/CAN gateway firmware (`ble_esp32/`)
> Build framework: ESP-IDF 6.0.1

---

## 13. Master overview

`ble_esp32/` is the BLE/CAN gateway firmware on the **ESP32-C3-MINI-1-H4** (RISC-V, 4 MB Flash, native USB), with **no local motor and no MT6701** — a pure supervise/forward role. Responsibilities:

- Receive iOS/Web host commands over **BLE (NUS protocol) + UART0 (115200 8N1)**;
- After validation, forward them over **CAN (50 kbps)** to the APM32 slaves;
- Aggregate slave feedback and return it as **JSON** over both BLE and UART;
- Bridge firmware OTA (host UART XMODEM-1K ↔ slave bootloader CAN frames);
- Drive the local UI: 1 on-board WS2816C status LED + 2 external WS2812 strips + 3 buttons.

> **C3-MINI-1 note**: GPIO11–17 are bonded to the internal SPI Flash and **cannot be used as I/O**.

### 13.1 Key specifications

| Item | Value | Source |
|------|-------|--------|
| Chip | ESP32-C3-MINI-1-H4 | `board_config.h:8` |
| ESP-IDF | 6.0.1 | `sdkconfig` |
| CAN | TX=IO7, RX=IO6, 50 kbps | `board_config.h:24,27`, `hal_can_esp32.c` |
| UART | UART0, 115200 8N1, 4 KB RX ring | `board_config.h:17`, `hal_uart_esp32.c` |
| BLE device name | `"VeryFun BLE"` | `sdkconfig` |
| BLE service/characteristics | 0xFFE0 / TX 0xFFE1 (Notify) / RX 0xFFE2 (Write) | `hal_ble_esp32.c:37-39` |
| Control loop | 10 ms | `app_config.h:80` |
| Status LED | WS2816C @ IO0 (SPI2_HOST backend) | `board_config.h:45,48` |
| Strips | 2×WS2812, 6 LEDs each, IO4(RMT1)/IO5(RMT2) | `board_config.h:75,78,81` |
| Buttons | BUT1=IO3, BUT2=IO10, BOOT=IO9 (active-low pull-up) | `board_config.h:55,58,68` |

---

## 14. Three-layer architecture

The code is organized in three layers — **config / hal / app** — to ease porting to other chips (swap the HAL implementation, keep the app and the `hal_*.h` interfaces):

```
config/   board_config.h (pins/peripheral params), app_config.h (control constants/CAN IDs)
   │
app/      chip-independent application logic
   │  gateway · ble_message · buttons · indicator · lightshow
   │  height_map · config_mgr · enum_logic · enum_manager · ota
   │  (call the hal_* interfaces)
hal/      hardware-abstraction interfaces hal_*.h  +  ESP32 impl hal_*_esp32.c
          NimBLE / TWAI / UART / led_strip(RMT,SPI) / GPIO / NVS / timer
   │
main.c    startup init, tasks, 10 ms main loop
```

### 14.1 Source-file inventory

**app/ (application logic):**

| File | Responsibility |
|------|----------------|
| `gateway.c/.h` | Command parsing, sequential motor-queue execution, CAN send/receive, calibration/enumeration handling (core) |
| `ble_message.c/.h` | JSON dual-channel send (UART0 + BLE simultaneously), 256 B internal buffer |
| `buttons.c/.h` | 3-button debounce and press/long-press detection (BOOT long-press 1.5 s triggers a whole-bus calibration) |
| `indicator.c/.h` | On-board status-LED color/blink state machine (red=error, blue=command received, green=CAN activity, blink=calibrating) |
| `lightshow.c/.h` | 5 modes per strip (OFF→SOLID→BLINK→BREATHE→RAINBOW) |
| `height_map.c/.h` | Angle ↔ height (0–254) sine mapping (operating window 1.5°–71.5°) |
| `config_mgr.c/.h` | Runtime config persistence (NVS), load at boot, rebroadcast to slaves after a CFG command |
| `enum_logic.c/.h` | Pure enumeration logic (host-side unit-testable): fold ACK observations, detect conflicts/missing, output ASSIGN |
| `enum_manager.c/.h` | Enumeration driver: periodic POLL, receive ACK, call logic, broadcast ASSIGN |
| `ota.c/.h` | XMODEM-1K (host UART) → CAN bootloader (0x7DD/0x7DE) bridge |

**hal/ (hardware abstraction + ESP32 impl):**

| File | Responsibility |
|------|----------------|
| `hal_ble_esp32.c` | NimBLE GATT service (NUS UUID), MTU 512, single connection |
| `hal_can_esp32.c` | TWAI driver (50 kbps), bus-off recovery, tx/rx counters |
| `hal_uart_esp32.c` | UART0 115200, 4 KB RX ring (holds 4× XMODEM-1K packets for OTA retransmit) |
| `hal_led_esp32.c` | On-board WS2816C (SPI2 backend, avoiding the strips' RMT channels), GRB |
| `hal_strip_esp32.c` | 2× WS2812 (RMT @ 10 MHz, 48 mem_block_symbols) |
| `hal_button_esp32.c` | GPIO input polling (active-low, software debounce) |
| `hal_storage_esp32.c` | NVS key-value store |
| `hal_system_esp32.c` | Delay, uptime, tick |

`main.c` tasks: `uart_rx_task` (accumulate host commands by line → `gateway_process_line()`), `ble_rx_callback` (BLE writes accumulated to a newline), `diagnostics_task` (print SYS/BLE/CAN status every 1 s, silent during OTA), and the main loop (10 ms: CAN health check → drain RX → advance motor queue → indicator/button/lightshow tick → periodic report).

---

## 15. BLE interface (NimBLE GATT Server)

The master is a BLE peripheral (GATT Server) using the **Nordic UART Service (NUS)** for iOS compatibility (`hal_ble_esp32.c`):

| Item | Value |
|------|-------|
| Device name | `"VeryFun BLE"` |
| Primary service UUID | `0xFFE0` |
| TX characteristic `0xFFE1` | NOTIFY (master → host) |
| RX characteristic `0xFFE2` | WRITE / WRITE_NO_RSP (host → master) |
| MTU | 512 bytes |
| Max connections | 1 (re-advertises automatically after disconnect) |

Data flow: host writes the RX characteristic → `ble_rx_callback` accumulates to a newline → `gateway_process_line()`; the master replies via `ble_message_send()` → TX characteristic Notify.

> Init robustness: peripheral init before BLE is made non-fatal so BLE always comes up (avoids "can't find VeryFun BLE").

---

## 16. CAN/TWAI & frame mapping

**Pins/baud**: TX=IO7, RX=IO6, `TWAI_TIMING_CONFIG_50KBITS()`, TX queue 20, RX queue 50 (`board_config.h`, `hal_can_esp32.c`). Health management: automatic bus-off recovery (`twai_initiate_recovery()`), maintaining TEC/REC and tx_ok/tx_fail/rx_count counters for diagnostics.

The master sends all frames via `gateway_can_send_checked(id, data, len, retries, tag)`, which reports failures as JSON. The frames the master **actively sends** to `MASTER_CAN_ID(0x000)` (`data[0]` is the command byte):

| Command | `data[0]` | Payload | Source |
|---------|-----------|---------|--------|
| Motion (per motor) | `0x05` | `[1]`=motor_id, `[2:3]`=pos_raw (big-endian, normalized 0–65535 over the slave's calibrated travel; the gateway encodes from its nominal 0–75° scale), `[4:5]`=speed (big-endian) | `gateway.c` `start_next_motor()` |
| Config broadcast | `0x02` | `[2:3]`=min_pwm, `[6]`=timeout_s, `[7]`=report_s | `gateway.c` `handle_cfg()` |
| Calibration broadcast | `0x02` | `[4]`=`CAN_CONFIG_CMD_CALIBRATE(0xA5)` | `gateway.c:189-208` |
| Emergency stop | `0x03` | — | `gateway.c` `handle_estop()` |

> Note: the slave-side base modes are defined in §5.3 (QUERY/CONTROL/CONFIG/ESTOP = 0x00–0x03). The motion frame's `data[0]=0x05` is the command byte the master uses for "move to target position", executed by the slave's position-control path.

> **Enumeration is quiesced before a calibration broadcast**: before sending CALIBRATE, the BLE/UART task sets the `enum_manager` hold-off flag (`enum_manager` runs POLL/OFFER/ASSIGN on the main-loop task), so enumeration traffic stops immediately; it then delays to drain in-flight enum frames, then sends CALIBRATE with retries. Otherwise a high-priority ASSIGN frame could bump the single un-retried CALIBRATE and leave some boards uncalibrated.

The frames the master **receives and parses** (`gateway_can_rx_handler`):

| ID | Meaning | Handling |
|----|---------|----------|
| `0x001`–`0x006` | Slave feedback: `data[0]>>5`=status bits, position | → JSON `{"motor":"DC","id":N,"status":...,"height":...}` |
| `0x7E1` | `ENUM_ACK`[id,uid32] | `enum_manager_on_ack()` |
| `0x100+id` event | Calibration limit `0xA7` / result `0xA6` | → JSON calibration event |
| `0x7DE` | OTA response (ACK/NAK/PONG/DONE) | OTA state machine |

---

## 17. Host command set

The host sends text lines over UART/BLE, dispatched by `gateway_process_line()` (`gateway.c:1003`):

| Command | Format | Effect / CAN mapping |
|---------|--------|----------------------|
| Motion | `timestamp,h1,h2,h3,h4,h5,h6[,limit]` (CSV heights 0–254) | Validate height range and adjacent difference, enqueue in order, send motion frames one by one (`data[0]=0x05`) |
| E-stop | `{"action":"estop"}` | Clear queue + broadcast ESTOP (`0x03`) |
| Query | `{"action":"query"}` | Report gateway status and trigger slave queries |
| Calibrate | `CALIB` / `{"action":"calibration"}` | Quiesce enumeration, then broadcast `CONFIG+0xA5`, collect limit/result events |
| Config | `CFG,max_diff,delay,min_pwm,timeout,report[,motor_start_delay]` | Store in NVS, broadcast config frame to slaves |
| One-shot debug | `ONESHOT,<id>,<height>` | **Debug**: send a single CONTROL position frame directly to one node (no queue, no retry), reply `oneshot_sent`; out-of-range `id`/`height` errors |
| OTA (app) | `OTA,node,size,crc32hex` + XMODEM-1K | Reboot the slave into the bootloader, bridge the binary to flash the app region |
| OTA (bootloader) | `OTABL,node,size,crc32hex` + XMODEM-1K | Running app self-flashes the boot region (brick risk) |

**Motor queue** (`gateway.c` `start_next_motor()`): sequential execution, waiting `motor_start_delay` (default 800 ms) between motors; on stall/timeout it skips that motor and emits a `queue_skip`/`queue_timeout` event.

**Runtime config** (`config_mgr`, in NVS): `max_diff` (adjacent-height-difference ceiling, default 20.0), `async_delay`, `min_pwm` (default 3500), `timeout_s` (default 6), `report_s` (default 1), `motor_start_delay` (default 800).

---

## 18. Host reporting protocol (JSON)

All reports are sent via `ble_message_send()` to **both** UART0 and BLE simultaneously. `id=0` is the gateway itself; `id=1–6` are slaves. Messages are line-delimited JSON.

> **Interface note (verified against `gateway.c` at `d0dccff`)**: motor feedback carries the position as **`height` (0–254)**, not an angle — the gateway converts angle ↔ height via its `height_map` sine mapping (operating window 1.5°–71.5°). The legacy host-protocol document (v1.0) that used `pos` in degrees and an angle range is superseded; the catalog below reflects the current firmware.

### 18.1 Periodic & motor status

Reported automatically every `report_s` seconds (default 1 s), and on every state change:

```json
{"motor":"DC", "id":0, "status":"gateway_alive"}                   // gateway heartbeat
{"motor":"DC", "id":1, "status":"running", "height":120}          // motor feedback
{"motor":"DC", "id":1, "status":"arrived", "height":220}
{"motor":"DC", "id":1, "status":"standby", "height":0}
{"motor":"DC", "id":1, "status":"sensor_error", "msg":"Motor 1 encoder read failed", "height":0}
{"motor":"DC", "id":1, "status":"sensor_recovered", "msg":"Motor 1 encoder recovered", "height":120}
```

Motor `status` values: `running` / `arrived` / `standby` / `sensor_error` / `sensor_recovered`.

### 18.2 Queue scheduling

The gateway runs motors sequentially (one at a time). Lifecycle events:

```json
{"motor":"DC", "status":"queue_created", "count":4, "msg":"Motors will run sequentially"}
{"motor":"DC", "status":"queue_start", "id":2, "target":230.00}
{"motor":"DC", "status":"queue_retry", "id":2, "attempt":1, "msg":"Stalled, re-issuing command"}
{"motor":"DC", "status":"queue_done", "id":2}
{"motor":"DC", "status":"queue_skip", "id":3, "msg":"Motor stalled"}
{"motor":"DC", "status":"queue_timeout", "id":4, "msg":"Motor timeout, skipping"}
{"motor":"DC", "status":"queue_complete", "msg":"All motors completed"}
```

`queue_retry` re-issues the command to a stalled motor before giving up; on exhausting retries it emits `queue_skip`. A `queue_timeout` fires when waiting for a motor to arrive exceeds the queue wait window.

### 18.3 Command responses

```json
{"motor":"DC", "status":"estop_triggered"}                                  // {"action":"estop"}
{"motor":"DC", "id":1, "status":"queried", "height":225}                    // {"action":"query"}
{"motor":"DC", "status":"oneshot_sent", "id":3, "height":120, "ok":true}    // ONESHOT,3,120
{"motor":"DC", "status":"config_updated", "max_diff":20.0, "delay":50, "min_pwm":4500, "timeout":6, "report_rate":1, "motor_start_delay":800}   // CFG,...
```

### 18.4 Calibration events

Sequence emitted in response to `CALIB` / `{"action":"calibrate"}` (the gateway first e-stops and clears the queue, then broadcasts `CONFIG+0xA5`):

```json
{"motor":"DC", "status":"calibration_started", "msg":"Calibration started for all nodes"}
{"motor":"DC", "id":2, "status":"calibration_limit", "direction":"forward", "raw_angle":75.00, "raw_count":13011}
{"motor":"DC", "id":2, "status":"calibration_limit", "direction":"reverse", "raw_angle":0.50, "raw_count":9335}
{"motor":"DC", "id":2, "status":"calibrated", "msg":"Calibration succeeded", "reverse_raw":0.50, "forward_raw":74.80, "raw_span":74.30}
{"motor":"DC", "status":"calibration_complete", "msg":"All calibration reports received"}
```

Failure / timeout:

```json
{"motor":"DC", "id":2, "status":"calibration_failed", "msg":"Calibration failed"}
{"motor":"DC", "status":"calibration_timeout", "msg":"Calibration timed out"}
```

`calibration_complete` is emitted only after all `MOTOR_TOTAL_COUNT` (6) nodes report a result; with fewer nodes on the bus it ends with `calibration_timeout` after 30 s even though each present node calibrated successfully.

### 18.5 OTA progress

During an `OTA`/`OTABL` transfer the host UART carries the binary XMODEM stream, so `progress` frames go out over **BLE only**; `start` / `done` / `error` go to both channels:

```json
{"motor":"DC", "ota":"start", "id":2, "size":21760}
{"ota":"progress", "sent":8192}
{"motor":"DC", "ota":"done", "id":2}
{"motor":"DC", "ota":"error", "msg":"target did not enter bootloader"}
```

### 18.6 Errors & warnings

```json
{"motor":"DC", "status":"error", "msg":"Timestamp expired"}                                  // stale command timestamp
{"motor":"DC", "status":"error", "msg":"Height out of range"}                                // commanded height outside 0–254
{"motor":"DC", "status":"error", "msg":"Adjacent height limit exceeded! Max height diff is 20.0"}
{"motor":"DC", "status":"error", "msg":"CAN transmit failed: broadcast_or_command, id=0x000"}
{"motor":"DC", "status":"error", "msg":"ESTOP send failed after 3 retries"}
{"motor":"DC", "status":"error", "msg":"CAN bus-off, recovering"}
{"motor":"DC", "status":"warning", "msg":"CAN error: TEC=100, REC=98"}                       // TEC or REC > 96
```

### 18.7 Channels & quick reference

**Dual-channel output**: every message is sent over UART0 (115200 8N1, wired host) and BLE (NUS, iOS/wireless) simultaneously, via `ble_message_send()` / `ble_message_send_fmt()`.

| Category | `status` values | Trigger |
|----------|-----------------|---------|
| Gateway heartbeat | `gateway_alive` | Timed (every `report_s`) |
| Motor status | `running` / `arrived` / `standby` / `sensor_error` / `sensor_recovered` | Timed + event |
| Queue | `queue_created` / `queue_start` / `queue_retry` / `queue_done` / `queue_skip` / `queue_timeout` / `queue_complete` | Event |
| Command response | `estop_triggered` / `queried` / `oneshot_sent` / `config_updated` | Command |
| Calibration | `calibration_started` / `calibration_limit` / `calibrated` / `calibration_complete` / `calibration_failed` / `calibration_timeout` | Command + CAN event |
| OTA | `ota:start` / `ota:progress` / `ota:done` / `ota:error` | Command |
| Errors / warnings | `error` / `warning` | Exception |

**Host parsing tip**: `motor` is always `"DC"` and `status` is always present; `id`, `height`, `target`, and `msg` are conditional. Branch on `status`: queue states start with `queue_`, exception states are `error`/`warning`, and OTA messages carry an `ota` key instead of `status`.

---

## 19. Node-ID enumeration (master side)

Pairs with §6 (slave side). The master drives it via `enum_manager`, with the pure logic in `enum_logic` (host-side unit-testable, `test_enum_logic` 41/41 passing):

1. Broadcast **`ENUM_POLL` (0x7E3)** to roll-call (empty frame). The master records the POLL send time; every slave latches its boot age (ms since app start) at the same broadcast instant.
2. Slaves reply **`ENUM_ACK` (0x7E1)** `[id, uid32, boot age LE24]` (age 0 = no POLL heard yet / legacy 5-byte ACK).
3. `enum_manager` converts each report to an absolute **boot-instant estimate** in the master clock — `boot_est = POLL send time − reported age` (mod 2²⁴ ms) — so reports from different cycles stay comparable; `enum_logic` then dedups by UID, sorts ascending `boot_est` (signed 24-bit circular compare; earliest boot = id 1 = electrically closest to the master), and folds **conflicts** (multiple UIDs on one id → keep one, relocate the rest) and **missing** boards (no ACK for several cycles → release the id).
4. For each relocation it broadcasts **`ENUM_ASSIGN` (0x7E2)** `[target id, target uid32]`.
5. Once all are ready it patrols at ~1 Hz; paused during OTA/calibration. The roster locks after 3 stable full cycles; a locked roster no longer re-sorts (a soft-rebooted board keeps its id).

> **Why latch-per-POLL, not freeze-on-first-POLL**: the original by-time scheme froze the slave's boot counter at the *first* POLL the slave received. Boards booting after the master's first POLL (or losing one POLL to the 3-deep RX FIFO) froze on a *later* POLL, inflating their age by whole poll periods and jumping to the front of the order. Re-latching at every POLL and anchoring each report to that cycle's POLL send time removes the aliasing: a lost POLL just means no fresh observation that cycle. Both firmwares must be flashed together for this (an old slave's frozen tick would be re-anchored each cycle and drift against new slaves).

> **Enumeration quiesce before calibration**: when calibration is triggered, the BLE/UART task first sets the `enum_manager` hold-off flag so the main-loop task stops emitting POLL/OFFER/ASSIGN, then delays to drain in-flight enum frames, then broadcasts CALIBRATE — avoiding a high-priority ASSIGN frame bumping the single calibration frame (see §16).

The scheme is independent of power-on order and robust to OTA soft restarts. Hardware-validated: clean 1–6 enumeration.

---

## 20. OTA bridge (master side)

The host runs **XMODEM-1K** over UART; the master bridges it to the slave bootloader's CAN frames (`0x7DD` downstream / `0x7DE` upstream, `ota.c`):

1. Host sends `OTA,node,size,crc32hex`.
2. The master reboots the target into the bootloader (`CONFIG 0xB0`) and waits for **PING(0xA4)→PONG(0x52)**.
3. **START(0xA0)**: announce size, erase the region → wait for ACK.
4. XMODEM receive loop: for each 1K packet received, split it into 6-byte **DATA(0xA1)** frames and forward over CAN, stop-and-wait with retransmit.
5. **END(0xA2)**: CRC32 check. **GO(0xA3)**: jump to run.
6. During XMODEM, progress is reported over **BLE only** (UART prints would corrupt the binary stream); `ota_is_active()` pauses the main loop and the diagnostics task to protect the CAN RX queue.

The `OTABL` (`CONFIG 0xB2`) variant: the app itself receives and writes the boot region (**brick risk on power loss, SWD-recoverable only, not yet hardware-validated**). See §11 for the architecture and the README for the operator runbook.

---

## 21. Local UI

**Status LED** (single on-board WS2816C @ IO0, SPI backend): red=error (10 ticks), green=CAN activity (3 ticks), blue=command received (5 ticks), blinking=calibrating (~2 Hz).

**Strips** (2× WS2812, 6 LEDs each, RMT backend): Strip0(IO4) toggled by BUT1, Strip1(IO5) toggled by BUT2; mode cycle OFF→SOLID→BLINK→BREATHE→RAINBOW.

**Buttons** (active-low pull-up): BUT1(IO3) toggles Strip0, BUT2(IO10) toggles Strip1, BOOT(IO9) **long-press 1.5 s → trigger a whole-bus calibration** (IO9 is the C3 strapping/BOOT pin — must be high at reset, then usable as a normal input).

---

## 22. System handover & power-on self-check

> This section was merged from the former `交接规格书.md` (handover spec) and verified line-by-line against the current code; outdated descriptions in the original (fixed `MY_MOTOR_ID=1`, manual id changes, ESP32-S3 slave reference, old master pins GPIO4/5+MT6701) have been removed.

### 22.1 Power-on self-check procedure

1. **Hardware check**: CANH/CANL wiring, 120 Ω terminators at both ends, common ground across boards, motor power, MT6701 magnet position and air gap.
2. **Node enumeration**: after power-on each APM32 is enumerated by the ESP32 master and automatically gets an id 1–6 (**no manual id change needed**); UNSET nodes do not respond to motor commands. Mechanism: §6 / §19.
3. **Connect the master**: open `tests/web/web_ble_test.html` in a browser, connect to BLE device `VeryFun BLE`.
4. **Query**: send `{"action":"query"}`, confirm the gateway (`id:0`) and each slave (`id:1–6`) return JSON feedback.
5. **Calibrate**: on first use or with no valid calibration, calibrate first (host `CALIB` / `{"action":"calibrate"}`, or long-press the master BOOT key 1.5 s to trigger a whole-bus calibration). Watch each node report forward/reverse limit events and a `calibrated` result. **Calibration is an open-loop drive into the mechanical hard stops — the first run must be supervised, e-stop ready.**
6. **Coordinated move**: send all motors to `50%` height, confirm the queue `queue_start → arrived → queue_complete`.
7. **End-stop margins**: test `0%` / `100%`, confirm the software margin does not hit the mechanical limit (operating window 1.5°–71.5°).
8. **E-stop**: hit e-stop mid-motion, confirm the motor stops and reports `estop_triggered`.
9. **Persistence**: change `CFG` then restart the gateway, confirm the master NVS config persists; calibrate then power-cycle a slave, confirm it reloads its calibration map from Flash (`calib_ok` still 1).

### 22.2 Handover notes (verified against code)

- **The external interface is a height value `0–254` (`-1`=ignore that motor), not an angle.** Adjacent-difference limiting compares heights too. Angle ↔ height is the master's `height_map` sine mapping (operating window 1.5°–71.5°). The old "angle command" description no longer applies.
- **Currently a sequential queue**: only one motor starts at a time (inter-motor gap `motor_start_delay`, default 800 ms), not 6 in parallel. Parallel motion would require re-evaluating power peak and mechanical interference.
- **APM32 Flash persists only the calibration map** (`raw_at_min_deg`/`raw_at_max_deg`/`mapped_min_deg`/`mapped_max_deg` + CRC32, see §10.2). `min_pwm`/`timeout_s`/`report_s` are **not** stored in APM32 Flash — they are pushed by the master via CONFIG frames on every power-on; the master persists them in NVS (`config_mgr`).
- **Node id is no longer fixed or stored in Flash**: it is master-enumerated on every power-on (§6). `MY_MOTOR_ID=1` is only the bootloader's fallback when the app never ran.
- **Mixed CAN endianness** (`can_service.c`): position, speed, and PWM in control/config frames and in regular feedback frames are **big-endian**; the raw angle (int32 ×100) and span (uint16 ×100) in the calibration limit (`0xA7`) / result (`0xA6`) events are **little-endian**. When changing the protocol, sync master, slave, and tests.
- **First power-on with no valid calibration auto-calibrates at boot** (`main.c` `needBootCalib` branch).

---

## 23. Macro quick-reference (both parts)

```c
/* ---- CAN IDs (consistent on both sides) ---- */
MASTER_CAN_ID           0x000   /* master→bus: motor commands */
/* 0x001-0x006  slave feedback   0x100+id  slave events */
CAN_STD_ID_ENUM_OFFER   0x7E0   CAN_STD_ID_ENUM_ACK    0x7E1
CAN_STD_ID_ENUM_ASSIGN  0x7E2   CAN_STD_ID_ENUM_POLL   0x7E3
OTA_CAN_ID_REQ          0x7DD   OTA_CAN_ID_RESP        0x7DE

/* ---- base modes / command bytes ---- */
CAN_CMD_QUERY 0x00  CAN_CMD_CONTROL 0x01  CAN_CMD_CONFIG 0x02  CAN_CMD_ESTOP 0x03
/* master motion-frame command byte data[0]=0x05 */
CAN_CONFIG_CMD_CALIBRATE 0xA5  CAN_EVENT_CMD_CALIBRATION_RESULT 0xA6
CAN_EVENT_CMD_CALIBRATION_LIMIT 0xA7
CAN_CONFIG_CMD_REBOOT_BOOTLOADER 0xB0  CAN_CONFIG_CMD_UPDATE_BOOTLOADER 0xB2

/* ---- OTA opcodes ---- */
OP:  START 0xA0  DATA 0xA1  END 0xA2  GO 0xA3  PING 0xA4
ST:  ACK 0x50  NAK 0x51  PONG 0x52  DONE 0x53

/* ---- APM32 addresses ---- */
UID  0x1FFFF7E8 / 0x1FFFF7EC / 0x1FFFF7F0
OTA_APP_BASE 0x08004000   OTA_CALIB_BASE 0x0801FC00   OTA_BKP_MAGIC 0xB007

/* ---- ESP32 BLE / pins ---- */
device name "VeryFun BLE"   service 0xFFE0   TX 0xFFE1(Notify)   RX 0xFFE2(Write)
CAN TX=IO7 RX=IO6   UART0 115200   LED=IO0   STRIP IO4/IO5   BUT IO3/IO10/BOOT IO9
```

---

## Appendix A · Document version history

> **Versioning convention**: the document version is independent of the firmware/hardware versions. Each revision records three baselines — **document version**, **code baseline** (git short hash), and **companion hardware-spec version** — for traceability. Revisions update both the header block and the table below. When firmware source disagrees with this document, the source wins (see footer).

| Doc version | Date | Code baseline | Companion HW spec | Main changes |
|------|------|----------|----------------|----------|
| **v1.3** | 2026-06-17 | `d0dccff` | APM32 `HW_Spec_V1.2`, ESP32-C3 `BT_Controller_HW_Spec_V1.0` | Consolidated all standalone docs into this single reference and translated the whole document to **English**. Merged the OTA-over-CAN architecture (former `FIRMWARE_OVER_CAN.md`) into §11 and the full host reporting protocol (former `HOST_REPORTING_PROTOCOL.md`, reconciled to the current height-based interface) into §18. Moved all environment-setup, build, flash, OTA-operator, and test instructions to `README.md`; removed the build/flash/test chapters from this spec. Deleted the five standalone docs (DEV_ENV, TESTING, FIRMWARE_OVER_CAN, FLASHING_ALL_BOARDS_OVER_CAN, HOST_REPORTING_PROTOCOL). |
| **v1.2** | 2026-06-17 | `d0dccff` | APM32 `HW_Spec_V1.2`, ESP32-C3 `BT_Controller_HW_Spec_V1.0` | Corrected the repo-wide hardware-spec version reference **V1.4 → V1.2** (the repo archives V1.2, there is no V1.4 file; the spec's internal label is V1.2 / 2026-05-27, and its overcurrent 1.0 A / stall 0.8 A·500 ms match the firmware). Synced `README.md`, `app_config.h`, `main.c` comments. Added this version-history appendix. Synced the in-repo twin to v1.2 and renamed it `docs/技术文档.md` → `docs/esp32c3-apm32f103_firmware_specs.md`. |
| **v1.1** | 2026-06-16 | `d0dccff` | V1.2 / V1.0 | Startup **kick pulse** (6000 PWM / 30 ms); stall detection changed from a per-cycle speed gate to **net-progress accumulation** (300/450 cycles, `STALL_PROGRESS_DEG`); current protection changed to **centi-degree net progress** + a per-command **re-trigger grace** (`STALL_RECOVERY_GRACE_MS`), skipped during startup; calibration **direction anchoring**; added the host `ONESHOT` debug command; **enumeration quiesce** before a calibration broadcast; test tree moved to `tests/integration/`, added `hil_system` (L3/L4) and `test_stall_recovery`. |
| **v1.0** | 2026-06-08 | `c9309fe` | (comment mislabeled V1.4, actually V1.2) | Initial combined two-MCU firmware technical reference, covering the APM32 slave and ESP32-C3 master, CAN protocol, calibration, OTA, local UI, and the handover self-check. |

> **Companion hardware baseline (at v1.2+)**: APM32 motor-control board PCBA `APM32_DRV8876_V1.2` (spec `APM32_Motor_Controller_HW_Spec_V1.2`, 2026-05-27, archived under `hardware/motor-control-apm32/`); ESP32-C3 master board spec `BT_Controller_HW_Spec_V1.0` (archived under `hardware/esp32-c3-mini/`). Hardware-spec change logs: each `hardware/*/changes/CHANGELOG.md`.

---

*This document was generated by cross-checking against code (`d0dccff`). When the code and this document disagree, the source files win: APM32 side `motor_control_apm32/app/Include/app_config.h`, `board_config.h`, `common/ota_layout.h`, `app/Source/{motor_controller.c,control_protection.c,main.c}`; ESP32 side `ble_esp32/main/config/{app_config.h,board_config.h}`, `main/app/gateway.c`, `main/hal/hal_*_esp32.c`. Setup, build, flash, OTA operation, and testing: see [`../README.md`](../README.md).*
