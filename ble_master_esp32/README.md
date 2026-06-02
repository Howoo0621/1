# DC Motor Gateway Controller

An ESP-IDF based DC motor gateway control project. The current target is the ESP32-C3-MINI-1-H4. This board acts as a BLE/CAN gateway: it has no MT6701 hall sensor and no local motor of its own. The codebase is decoupled into a "configuration layer / hardware abstraction layer / application layer" structure, which makes it easy to later add Bluetooth communication, OTA, multi-node coordination, and to port the firmware to other MCU platforms.

## 1. Project Goals

This project mainly addresses the following:

- Split the originally single-file control logic into clean modules
- Isolate hardware-specific code from business logic to reduce porting cost
- Reserve structural room for later additions such as BLE, OTA, and more sensors/actuators
- Preserve existing functionality:
  - Receiving control commands over UART
  - Distributing multi-motor targets over CAN/TWAI
  - CAN/TWAI feedback aggregation and forwarding
  - Persistent parameter storage
  - LED status indication
  - Two push buttons for local input
  - External WS2812 strip indicators

## 2. Board Hardware (ESP32-C3-MINI-1-H4)

This board is a pure BLE/CAN gateway with no local motor and no MT6701 hall sensor. The following peripherals are present:

| Peripheral | GPIO | Notes |
|------------|------|-------|
| Push button BUT1 | IO3 | Local input button 1 |
| Push button BUT2 | IO10 | Local input button 2 |
| WS2812 strip 1 | IO4 | External addressable LED strip |
| WS2812 strip 2 | IO5 | External addressable LED strip |
| Onboard status LED | IO0 | Driven over SPI |

The CAN TX/RX pins, UART port, and other bus pins are defined in `board_config.h`.

## 3. Current Directory Structure

```text
main/
├── app/
│   ├── config_mgr.c / .h
│   ├── gateway.c / .h
│   ├── indicator.c / .h
│   └── motor_ctrl.c / .h
├── config/
│   ├── app_config.h
│   └── board_config.h
├── hal/
│   ├── hal_can.h / hal_can_esp32.c
│   ├── hal_led.h / hal_led_esp32.c
│   ├── hal_motor.h / hal_motor_esp32.c
│   ├── hal_sensor.h / hal_sensor_esp32.c
│   ├── hal_storage.h / hal_storage_esp32.c
│   ├── hal_system.h / hal_system_esp32.c
│   └── hal_uart.h / hal_uart_esp32.c
├── CMakeLists.txt
├── DC_ESP32.c
├── DC_ESP32_ID1.c
├── DC_ESP32_ID1_MCPWM.c
├── idf_component.yml
└── main.c
```

## 4. Layer Overview

### 4.1 `config/` — Configuration Layer

Centralizes parameter management.

#### `board_config.h`
Board-level hardware definitions, normally tied to a specific chip, PCB, and pinout, for example:

- Motor PWM pins
- MCPWM timer resolution and period
- ADC channels
- CAN TX/RX pins
- LED pins
- UART port
- CAN queue length

If you are only swapping boards or pins, change this first.

#### `app_config.h`
Application parameter definitions, more closely related to business logic, for example:

- PD parameters `MOTOR_KP` / `MOTOR_KD`
- Control period `CONTROL_LOOP_MS`
- Allowed error `MOTOR_ALLOW_ERROR`
- Default maximum speed
- Stall threshold
- Default timeout `DEFAULT_TIMEOUT_S`
- Default report period `DEFAULT_REPORT_S`
- Angle command range, currently `90° ~ 170°`

If you are tuning control parameters, change this first.

---

### 4.2 `hal/` — Hardware Abstraction Layer

The HAL layer is only responsible for "driving the hardware"; it does not make business decisions.

It is currently split into the following modules:

- `hal_motor`: motor MCPWM output
- `hal_sensor`: ADC angle sampling
- `hal_can`: CAN/TWAI communication
- `hal_uart`: serial reception
- `hal_led`: RGB indicator
- `hal_storage`: parameter persistence
- `hal_system`: system delay abstraction

This is the **chip-specific layer**.

If in the future you switch from ESP32 to STM32, GD32, NXP, TI, or another platform, the main work is:

1. Keep the `.h` interfaces unchanged
2. Rewrite the corresponding `hal_xxx_xxxplatform.c`
3. Leave the application layer `app/` untouched as much as possible

For example:

- `hal_can_esp32.c` → `hal_can_stm32.c`
- `hal_uart_esp32.c` → `hal_uart_stm32.c`
- `hal_storage_esp32.c` → `hal_storage_stm32.c`

---

### 4.3 `app/` — Application Layer

This layer holds the core control logic and, in principle, should not depend directly on any particular chip SDK.

#### `motor_ctrl`
Handles the local motor control loop:

- Target angle setting
- PD control
- Arrival detection
- Stall detection
- Timeout protection
- Current status output

#### `gateway`
Handles the gateway protocol and command processing:

- Parsing UART commands
- Checking whether the timestamp is stale
- Checking the valid angle range
- Checking whether the angle difference between adjacent motors exceeds the limit
- Issuing CAN commands to other motor nodes
- Handling emergency-stop / query / configuration commands
- Receiving CAN status feedback

#### `config_mgr`
Handles runtime parameter management:

- `max_diff`
- `async_delay`
- `min_pwm`
- `timeout_s`
- `report_s`

and persists them to non-volatile storage via `hal_storage`.

#### `indicator`
Handles LED status blinking logic:

- Error indication
- Command-received indication
- CAN-feedback-received indication

---

### 4.4 `main.c`

Used for system assembly:

- Initialize each module
- Create the UART receive task
- Schedule the following in the main loop:
  - CAN bus state maintenance
  - CAN receive handling
  - Motor control update
  - Indicator timing
  - Periodic status reporting

`main.c` should ideally only "wire the modules together" and avoid evolving back into a catch-all file.

## 5. Module Relationships

A simplified view:

```text
UART / CAN / ADC / PWM / NVS / LED
          ↑
         HAL
          ↑
  gateway / motor_ctrl / config_mgr / indicator
          ↑
         main.c
```

It can also be understood as:

- `main.c` handles scheduling
- `app/` handles logic
- `hal/` handles hardware
- `config/` handles parameters

## 6. Currently Implemented Features

### 6.1 Local Motor Control

- Closed-loop angle control based on ADC feedback
- A lightweight trapezoidal velocity trajectory generates the virtual target for the position loop, bounding maximum velocity and maximum acceleration
- Output is computed with velocity feedforward + PD and the motor is driven via MCPWM
- Supports target angle control
- Supports speed-limit control

### 6.2 Protection Mechanisms

- Target arrival detection
- Stall detection
- Maximum-motion-time timeout protection
- Angle command range protection
- Adjacent-motor angle difference protection
- Stale-timestamp protection

### 6.3 Communication Capabilities

- Receiving host commands over UART
- CAN broadcast / point-to-point coordinated control
- Periodic feedback of local status
- Receiving status feedback from other nodes

### 6.4 Parameter Persistence

The following runtime parameters are currently persisted:

- `max_diff`
- `async_delay`
- `min_pwm`
- `timeout_s`
- `report_s`

They are retained across power cycles.

### 6.5 MCPWM Version Sync Logic

The current modular code has been switched from the LEDC scheme of the original `DC_ESP32_ID1.c` to the MCPWM scheme of `DC_ESP32_ID1_MCPWM.c`. The main synced items are:

- `hal_motor_esp32.c` no longer uses `driver/ledc.h`; it now uses `driver/mcpwm_prelude.h`
- The MCPWM timer is configured as:
  - `resolution_hz = 10000000`
  - `period_ticks = 2000`
  - PWM frequency is roughly 5 kHz
- When the motor rotates forward:
  - Channel A outputs PWM
  - Channel B is forced low
- When the motor rotates in reverse:
  - Channel B outputs PWM
  - Channel A is forced low
- When the motor stops:
  - Both channels A and B are forced low
- The CAN bit rate is synced to `TWAI_TIMING_CONFIG_50KBITS()`
- The angle command range is synced to `180° ~ 270°`
- New lightweight motion parameters:
  - `TRAJ_MAX_VEL_DPS = 120 °/s`: trapezoidal trajectory maximum velocity
  - `TRAJ_MAX_ACCEL_DPS2 = 360 °/s²`: trapezoidal trajectory maximum acceleration
  - `TRAJ_VEL_FF_GAIN = 8 PWM/(°/s)`: velocity feedforward gain
- New dynamic parameters:
  - `timeout_s`: motion timeout protection time, in seconds
  - `report_s`: periodic status reporting interval, in seconds
- At startup, the node delays `MY_MOTOR_ID * 10 ms` to stagger simultaneous startup of multiple nodes and avoid bus contention
- After initialization completes, it waits 500 ms and then broadcasts the current configuration onto the CAN bus
- Each time a `CFG` configuration command is received and saved, the new configuration is also immediately broadcast onto the CAN bus

## 7. Command Format

### 7.1 Normal Motion Command

Format:

```text
timestamp,a1,a2,a3,a4,a5,a6[,limit]
```

Description:

- `timestamp`: timestamp, used to reject out-of-order or stale commands
- `a1 ~ a6`: target angles for the 6 motors
- `-1.0` means this motor is ignored for this command
- `limit`: optional, dynamically overrides the adjacent-motor angle difference limit

Example:

```text
1710000000000,220,230,240,-1,250,260,25
```

Meaning:

- Motor 1 target 220°
- Motor 2 target 230°
- Motor 3 target 240°
- Motor 4 skipped
- Motor 5 target 250°
- Motor 6 target 260°
- Adjacent angle difference limit is 25°

---

### 7.2 Emergency-Stop Command

```json
{"action":"estop"}
```

Effect:

- The local motor stops immediately
- An emergency-stop command is broadcast over CAN

---

### 7.3 Query Command

```json
{"action":"query"}
```

Effect:

- The local node prints its current position
- A query frame is broadcast over CAN, asking other nodes to report their positions

---

### 7.4 Configuration Command

Format:

```text
CFG,max_diff,async_delay,min_pwm,timeout_s,report_s
```

Example:

```text
CFG,20,50,4500,6,1
```

Meaning:

- `max_diff = 20`
- `async_delay = 50 ms`
- `min_pwm = 4500`
- `timeout_s = 6 s`
- `report_s = 1 s`

This is saved to NVS and at the same time broadcast over CAN to sync the other nodes.

The configuration command also accepts shorter forms:

```text
CFG,max_diff,async_delay
CFG,max_diff,async_delay,min_pwm
```

If `timeout_s` or `report_s` is not provided, the currently saved configuration values continue to be used.

### 7.5 Calibration Command

Format:

```json
{"action":"calibrate"}
```

The bare line `CALIB` and `{"action":"calibration"}` are accepted as aliases.

Meaning:

- The gateway broadcasts an emergency stop, clears the motor queue, then broadcasts a
  CAN **CONFIG** frame to all nodes (`data[0]=0x02`, `data[1]=0x00`,
  `data[4]=0xA5` = `CAN_CONFIG_CMD_CALIBRATE`).
- Each slave runs its hall-sensor (MT6701) end-stop limit sweep, remaps the raw angle
  to the operating window, persists the map to flash, and reports progress over CAN.
- The gateway forwards `calibration_started` / `calibration_limit` / `calibrated` /
  `calibration_complete` JSON (and `calibration_failed` / `calibration_timeout` on
  error). See `HOST_REPORTING_PROTOCOL.md` §4.4 for the message schema.

## 8. Serial Output Format

The program prints JSON text via `printf` to make parsing on the host easy.

For example:

```json
{"motor":"DC", "id":1, "status":"running", "pos":123.45}
```

Possible status values include:

- `standby`
- `running`
- `arrived`
- `stalled`
- `queried`
- `config_updated`
- `estop_triggered`
- `error`

## 9. How to Port to Another Chip

The suggested porting order is:

### Step 1: Leave the application layer untouched
Try not to change:

- `main/app/gateway.c`
- `main/app/motor_ctrl.c`
- `main/app/config_mgr.c`
- `main/app/indicator.c`

### Step 2: Modify the board-level configuration
Modify:

- `main/config/board_config.h`

to adapt the new:

- MCPWM/PWM pins and timer parameters
- ADC channels
- UART port
- CAN pins
- LED pins

### Step 3: Rewrite the HAL implementation files
For example, when migrating to STM32:

- `hal_motor_stm32.c`
- `hal_sensor_stm32.c`
- `hal_can_stm32.c`
- `hal_uart_stm32.c`
- `hal_led_stm32.c`
- `hal_storage_stm32.c`
- `hal_system_stm32.c`

As long as the function signatures of these implementations match the existing `.h` files, the upper layers usually need no changes.

## 10. How to Add BLE / OTA

### 10.1 Adding Bluetooth Communication
Suggested new files:

```text
main/hal/hal_ble.h
main/hal/hal_ble_esp32.c
main/app/ble_service.h
main/app/ble_service.c
```

Suggested responsibilities:

- `hal_ble`: handles low-level Bluetooth advertising, connection, and transmit/receive
- `ble_service`: handles business protocol mapping, for example turning BLE commands into something `gateway_process_line()` can handle

### 10.2 Adding OTA
Suggested new files:

```text
main/hal/hal_ota.h
main/hal/hal_ota_esp32.c
main/app/ota_manager.h
main/app/ota_manager.c
```

Suggested responsibilities:

- `hal_ota`: wraps the platform OTA SDK
- `ota_manager`: manages the upgrade flow, version verification, and upgrade-status reporting

## 11. Suggested Future Optimizations

The structure is now decoupled, but if the project keeps evolving, the following directions are suggested:

### 11.1 Further Protocol Abstraction
You can further split the protocol encode/decode in `gateway.c` into:

- `protocol_uart.c`
- `protocol_can.c`
- `protocol_report.c`

This makes the gateway logic clearer.

### 11.2 Controller Strategy Abstraction
If in the future you need more than PD — PID, feedforward, trajectory planning — you can further split `motor_ctrl` into:

- `controller_pd.c`
- `controller_pid.c`
- `trajectory_planner.c`

### 11.3 Multi-Board Support
If the same logic needs to support multiple hardware revisions in the future, you can further split out:

```text
config/boards/
  esp32_board_a.h
  esp32_board_b.h
  stm32_board_a.h
```

and switch boards via compile-time options.

### 11.4 Stronger Task Decoupling
The task structure is currently fairly lightweight. If more features are added later, it is suggested to split into independent tasks:

- UART receive task
- CAN receive task
- Control loop task
- Status reporting task
- OTA task
- BLE task

## 12. Build Instructions

This project is based on ESP-IDF.

Example of a normal build flow:

```bash
idf.py build
idf.py flash
idf.py monitor
```

If the target chip is already configured, you can also directly run:

```bash
idf.py set-target esp32
idf.py build
```

## 13. Notes

- `main/DC_ESP32_ID1.c` is still kept as a reference to the original LEDC version
- `main/DC_ESP32_ID1_MCPWM.c` is still kept as a reference to the single-file MCPWM version
- What actually participates in the build is the new modular structure plus `main/main.c`
- Once the new architecture is confirmed stable, the old single-file implementations can be removed later
- When modifying `board_config.h` and `app_config.h`, it is recommended to record the reason for the change at the same time

## 14. Summary

The core value of this refactor is:

- From "all logic stuffed into one file" to a "layered, modular project"
- From "bound to a single-file ESP32 implementation" to a "portable interface architecture"
- From the "LEDC motor output scheme" upgraded to the "current MCPWM motor output scheme"
- From "hard to extend" to "able to naturally accept BLE, OTA, and more node capabilities"

If you would like, the next step could continue with one of the following two things:

1. Continue splitting the UART/CAN protocol in `gateway.c` into another layer
2. Directly reserve the extension interface skeletons for Bluetooth and OTA
