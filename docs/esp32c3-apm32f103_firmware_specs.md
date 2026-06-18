# PuttReal 电机控制器固件技术文档

> 适用对象：APM32F103CB 单通道闭环电机控制节点固件（`motor_control_apm32/`）
> 配套主控：ESP32-C3 BLE/CAN 网关（`ble_esp32/`）
> 文档版本：基于 `c9309fe`（feat: added calibration）整理
> 最后更新：2026-06-08

本文是整套固件的**整体技术参考**，覆盖两块 MCU：

- **第一部分 — APM32F103CB 从机固件**（`motor_control_apm32/`）：电机节点，闭环控制、标定、保护、CAN 协议、OTA。见第 1–14 章。
- **第二部分 — ESP32-C3 主控/网关固件**（`ble_esp32/`）：BLE/UART ↔ CAN 网关，节点 ID 分配、指令分发、遥测聚合、OTA 桥接、本地 UI。见第 15–25 章。

两者通过同一条 **50 kbps CAN 总线**协同：ESP32 是唯一主控，APM32 从机被动执行。各专题的操作手册见本 `docs/` 目录及各子模块（[DEV_ENV](../motor_control_apm32/docs/DEV_ENV.md) / [TESTING](../motor_control_apm32/docs/TESTING.md) / [FIRMWARE_OVER_CAN](FIRMWARE_OVER_CAN.md) / [FLASHING_ALL_BOARDS_OVER_CAN](FLASHING_ALL_BOARDS_OVER_CAN.md)）；ESP32 主机上报协议见 [HOST_REPORTING_PROTOCOL](HOST_REPORTING_PROTOCOL.md)。

### 系统拓扑

```
  iOS / Web 主机
       │ BLE (NUS, "VeryFun BLE") + UART0 115200 8N1
       ▼
  ┌──────────────────────┐
  │  ESP32-C3 主控/网关   │  第二部分
  │  (ble_esp32)         │
  └──────────┬───────────┘
             │ CAN 50 kbps（菊花链）
   ┌─────────┼─────────┬─────────┐
   ▼         ▼         ▼         ▼
 APM32#1  APM32#2  APM32#3 … APM32#6   第一部分
 (电机)   (电机)   (电机)     (电机)
```

---

# 第一部分 · APM32F103CB 从机固件

---

## 1. 系统概述

每个电机节点是一块 **APM32F103CBT6** 板，驱动一台**蜗轮蜗杆减速直流有刷电机**，通过 **MT6701 绝对式磁编码器**做闭环位置控制，并经 **CAN 总线（50 kbps）**与主控/其他节点通信。

- 多个节点（1–6 号）挂在同一条 CAN 总线上，组成菊花链。
- **ESP32-C3** 作为唯一主控：BLE/UART ↔ CAN 网关，负责节点 ID 分配、广播指令、聚合遥测、推送 OTA 固件。
- 固件分两段：**16 KB CAN 引导加载器（bootloader）** + **111 KB 应用程序（app）**，整套固件均可经 CAN 总线现场升级。

### 1.1 关键技术指标

| 项目 | 取值 | 来源 |
|------|------|------|
| MCU | APM32F103CBT6（Cortex-M3 @ 72 MHz） | `README.md`、`system_apm32f10x.c` |
| Flash / RAM | 128 KB / 20 KB | `ota_layout.h` |
| CAN 波特率 | 50 kbps | `board_driver.c`、`app_config.h` |
| 控制周期 | 10 ms（`CONTROL_LOOP_MS`） | `app_config.h:44` |
| 编码器 | MT6701，14 位绝对角，I²C 软件模拟 | `board_config.h`、`sensor_mt6701.c` |
| PWM | TIM3_CH4，5 kHz | `board_config.h:18` |
| 节点 ID 范围 | 1–6（主控分配） | `app_config.h:29-30` |
| 控制算法 | PD + 梯形速度规划 + 速度前馈 | `motor_controller.c` |

---

## 2. 硬件与引脚映射

参见硬件规格书 `APM32_Motor_Controller_HW_Spec_V1.4`。固件引脚定义集中在 `app/Include/board_config.h`。

| 功能 | 器件 | MCU 引脚 |
|------|------|----------|
| 电机驱动（PH/EN） | DRV8876 | `EN`=PB1（TIM3_CH4 PWM，5 kHz）、`PH`=PB0、`nSLEEP`=PA7、`nFAULT`=PA6 |
| 电流采样 | DRV8876 IPROPI → R8(2.2 kΩ) | PA0 / ADC1_IN0 |
| 角度反馈 | MT6701（I²C 软件位翻转） | `SDA`=PB10、`SCL`=PB11 |
| CAN | SIT65HVD230 收发器 | `RX`=PA11、`TX`=PA12 |
| 状态 LED | — | PB2 |
| 调试 UART1 | WCH USB-UART | `TX`=PA9、`RX`=PA10 @ 115200 8N1 |

电流换算（`board_config.h:23-26`）：IPROPI 增益 1000 µA/A，采样电阻 2.2 kΩ，ADC 满量程 4095 = 3300 mV。

> **注意：`board_config.h` 中 `BOARD_PWM_EN_PIN`/`BOARD_PWM_PH_PIN`/`BOARD_I2C_*` 等用的是 `GPIO_PIN_x` 宏，端口（GPIOA/GPIOB）在 `board_driver.c` 的初始化代码中绑定。改引脚时两处都要改。**

---

## 3. 内存布局（128 KB Flash / 20 KB RAM）

Flash 划分是引导器、应用、主控工具三方的"唯一真相来源"，定义在 `common/ota_layout.h`：

```
0x08000000 ┌──────────────────────────┐
           │  Bootloader   16 KB       │  apm32f103xb_boot.ld
0x08004000 ├──────────────────────────┤
           │  Application  111 KB      │  apm32f103xb_app.ld（OTA 目标区）
           │  (0x1BC00 = 113664 B)     │
0x0801FC00 ├──────────────────────────┤
           │  Calibration  1 KB        │  CRC32 保护，升级时不擦除
0x08020000 └──────────────────────────┘
```

`ota_layout.h` 关键宏：

```c
#define OTA_FLASH_BASE    0x08000000UL
#define OTA_BOOT_SIZE     0x00004000UL   /* 16 KB */
#define OTA_APP_BASE      0x08004000UL
#define OTA_CALIB_BASE    0x0801FC00UL   /* 最后 1 KB */
#define OTA_APP_END       OTA_CALIB_BASE
#define OTA_APP_CAPACITY  (OTA_APP_END - OTA_APP_BASE)  /* 0x1BC00 = 111 KB */
#define OTA_FLASH_PAGE    0x00000400UL   /* 1 KB 页 */
#define OTA_BKP_MAGIC     0xB007u        /* app→bootloader 软复位标志，存 BKP_DR1 */
```

### 3.1 链接脚本

| 场景 | 链接脚本 | Flash 范围 |
|------|----------|------------|
| App（`WITH_BOOTLOADER=ON`，默认） | `apm32f103xb_app.ld` | 0x08004000 起，111 KB |
| App（独立，无引导器） | `apm32f103xb_flash.ld` | 0x08000000 起，128 KB |
| Bootloader | `apm32f103xb_boot.ld` | 0x08000000 起，16 KB |

当 `WITH_BOOTLOADER=ON` 时，`system_apm32f10x.c` 会把中断向量表（VTOR）重定位到 `0x08004000`。

### 3.2 芯片唯一 ID 与备份寄存器

- **96 位芯片 UID**：`0x1FFFF7E8 / 0x1FFFF7EC / 0x1FFFF7F0`，`node_id.c` 把三个字异或折叠为 32 位，用于节点枚举区分两块板。
- **备份寄存器 BKP_DR**：可在 `SYSRESETREQ` 软复位中存活（非掉电存活）。`BKP_DR1` 存 `0xB007` 表示"app 请求停留在引导器"。

---

## 4. 源码结构

应用源码位于 `motor_control_apm32/app/Source/`，头文件在 `app/Include/`。

| 文件 | 职责 |
|------|------|
| `main.c` | 启动初始化、主控制循环、标定状态机、CAN 指令分发、UART 调试输出 |
| `motor_controller.c` | PD 闭环、梯形轨迹规划、角度冻结堵转检测、到位判定、故障处理 |
| `can_service.c` | CAN 协议解析、主控驱动的节点枚举（POLL/OFFER/ACK/ASSIGN）、帧分发与反馈 |
| `sensor_mt6701.c` | MT6701 I²C 软件位翻转驱动、原始角→标定角映射、读错计数 |
| `board_driver.c` | GPIO/PWM(TIM3_CH4)/CAN(50 kbps) 外设初始化、电机相位与占空比控制 |
| `adc_service.c` | ADC1 IPROPI 电流采样、原始值→mA 换算 |
| `calib_storage.c` | 标定数据 Flash 读写（0x0801FC00），CRC32 校验 |
| `control_protection.c` | 过流（≥1.0 A / 200 ms）与堵转电流（≥0.8 A + 角度冻结 / 500 ms）检测 |
| `bootloader_update.c` | 运行态 app 经 CAN 接收并刷写 16 KB 引导区（CONFIG ext_cmd=0xB2） |
| `node_id.c` | 读取芯片 UID，保存主控分配的 RAM 节点 ID（每次上电重新枚举） |
| `system_state.c` | 全局状态机（STOPPED/RUNNING/FAULT）、运行时间 |
| `system_tick.c` | 1 ms SysTick，供超时/防抖/上报计时 |
| `sensor_error.c` | MT6701 读错计数与健康阈值上报 |
| `system_apm32f10x.c` | 时钟配置（HSE 8 MHz → PLL 72 MHz）+ VTOR 重定位 |
| `test_shell.c` | 可选 UART 命令行（`-DBUILD_TEST_FIRMWARE=ON`，供 HIL 测试） |
| `crc32.c` | CRC32（多项式 0xEDB88320），标定与 OTA 共用 |
| `apm32f10x_int.c` / `syscalls.c` | 中断桩 / libc 桩 |

共享 OTA 协议（HAL 无关，引导器/app/主机测试共用）在 `common/`：`ota_protocol.{c,h}`、`ota_layout.h`。

---

## 5. CAN 总线协议（50 kbps）

### 5.1 波特率配置

由 PCLK1 = 36 MHz 分频得到 50 kbps（`board_driver.c`）：

```c
/* 50 kbps：36e6 / (45 * (1 + 13 + 2)) = 50000 */
canCfg.prescaler     = 45U;
canCfg.timeSegment1  = CAN_TIME_SEGMENT1_13;
canCfg.timeSegment2  = CAN_TIME_SEGMENT2_2;
canCfg.syncJumpWidth = CAN_SJW_1;
```

> 50 kbps 是为了匹配 ESP32 主控/网络（`TWAI_TIMING_CONFIG_50KBITS`）。硬件规格书里写的 "500 kbps default" 是能力说明，不是固件设置。

### 5.2 CAN 标识符分配

| CAN ID | 方向 | 用途 |
|--------|------|------|
| `0x000` (`MASTER_CAN_ID`) | 主控 → 总线 | 电机指令帧（所有从机解析） |
| `0x001`–`0x006` | 从机 → 主控 | 状态/位置/电流反馈（按节点 ID） |
| `0x100 + node_id` | 从机 → 主控 | 事件帧（标定结果/限位/故障） |
| `0x7E0` (`ENUM_OFFER`) | 主控 → 总线 | 向 UNSET 节点提供 ID：`data[0]`=offered id |
| `0x7E1` (`ENUM_ACK`) | 从机 → 主控 | 应答：`[0]`=id `[1..4]`=uid32 |
| `0x7E2` (`ENUM_ASSIGN`) | 主控 → 总线 | 冲突重定位：`[0]`=id `[1..4]`=目标 uid32 |
| `0x7E3` (`ENUM_POLL`) | 主控 → 总线 | 点名（无负载） |
| `0x7DD` (`OTA_CAN_ID_REQ`) | 主控 → 引导器 | OTA 固件下行 |
| `0x7DE` (`OTA_CAN_ID_RESP`) | 引导器 → 主控 | OTA 应答上行 |

### 5.3 指令帧结构

`can_service.h` 中的 `CanCommandFrame_t`：

```c
typedef struct {
    uint8_t  base_mode;        /* 0x00=QUERY 0x01=CONTROL 0x02=CONFIG 0x03=ESTOP */
    uint8_t  sub_mode;         /* 0=SPEED 1=POSITION 2=TIMED */
    uint8_t  target_id;        /* 0x00=广播，0x01–0x06=单点 */
    float    target_angle;     /* 目标角，度 */
    int16_t  value;            /* 速度（PWM 0–10000）或时间（ms） */
    uint16_t config_pwm;       /* 最小 PWM 阈值 */
    uint8_t  config_ext_cmd;   /* 扩展命令，见下 */
    uint8_t  config_timeout_s;
    uint8_t  config_report_s;
} CanCommandFrame_t;
```

**基本模式**（`app_config.h:83-86`）：`CAN_CMD_QUERY=0x00`、`CAN_CMD_CONTROL=0x01`、`CAN_CMD_CONFIG=0x02`、`CAN_CMD_ESTOP=0x03`。

**子模式**（`app_config.h:133-135`）：`SUB_MODE_SPEED=0`（开环 PWM）、`SUB_MODE_POSITION=1`（闭环位置）、`SUB_MODE_TIMED=2`（限时到位）。

**CONFIG 扩展命令**（`config_ext_cmd` 字段）：

| 宏 | 值 | 含义 |
|----|----|------|
| `CAN_CONFIG_CMD_CALIBRATE` | `0xA5` | 触发端到端标定扫描 |
| `CAN_EVENT_CMD_CALIBRATION_RESULT` | `0xA6` | （事件）标定结果上报 |
| `CAN_EVENT_CMD_CALIBRATION_LIMIT` | `0xA7` | （事件）限位上报 |
| `CAN_CONFIG_CMD_REBOOT_BOOTLOADER` | `0xB0` | 置 BKP 标志后软复位进引导器（升级 app 区） |
| `CAN_CONFIG_CMD_UPDATE_BOOTLOADER` | `0xB2` | 运行态 app 进入"接收新引导器"模式（升级引导区） |

> `0xB1`（旧 `RESET_NODE_ID`）已废弃保留：节点 ID 不再存 Flash，每次上电重新枚举，重排链路只需断电重启。

---

## 6. 节点 ID 枚举（主控驱动）

> ⚠️ 以 `app_config.h` 为准。`README.md` 里"按上电顺序自助分配并写入 Flash"的描述是**旧方案**，已被主控驱动方案取代（见 git log `1d25a70 feat: use master-driven ID assignment scheme`）。

机制（`app_config.h:11-35`、`can_service.c`）：

- 从机上电进入 **UNSET（0）** 状态，**不响应电机指令**，ID 只存于 RAM。
- 主控广播 **`ENUM_POLL`（0x7E3）** 点名 → 已分配从机回 **`ENUM_ACK`(id, uid)**。
- 主控广播 **`ENUM_OFFER`（0x7E0, data[0]=id）** → UNSET 从机暂取该 ID 并回 ACK。
- 同 ID 冲突时，主控广播 **`ENUM_ASSIGN`（0x7E2, [0]=新 id, [1..4]=目标 uid32）** 定向重定位。
- **退避**：从机收到 POLL/OFFER 后延迟 `(uid XOR s_ackSeq) % NODE_ID_ENUM_ACK_SPREAD_MS`（48 ms 窗口）再应答，错开总线冲突；残余冲突由主控用 ASSIGN 解决。

该方案与上电顺序无关，因此对 OTA 等绕过 PMOS 上电级联的软复位是鲁棒的。`ENUM_ACK` 携带 32 位芯片 UID 让主控区分两块板。已硬件验证：1–6 号干净枚举（修复 ACK 退避哈希后）。

引导器回退：若 app 从未运行（如恢复场景），引导器默认用 `MY_MOTOR_ID`(1)；广播 OTA（node=0xFF）仍可到达。

---

## 7. MT6701 磁编码器

绝对式磁编码器，14 位角度（0–16383 计数 = 0–360°），经 **I²C 软件位翻转**读取（`sensor_mt6701.c`）。

**寄存器/地址**（`board_config.h:20-22`）：7 位地址 `0x06`，角度高字节 `0x03`（bits13:6），低字节 `0x04`（bits5:0）。引脚 `SDA`=PB10、`SCL`=PB11（开漏，板上有上拉）。

**读取流程**：START → 写地址(0x06,W) → 写角度寄存器号 → STOP → START → 读 2 字节 → STOP；原始角 = `(ANGLE_H<<8)|ANGLE_L` 右移得到 14 位值。

**角度映射**：标定存 `raw_at_min_deg` / `raw_at_max_deg`，线性插值把原始计数映射到操作窗口。读失败时递增错误计数，超过 `SENSOR_ERROR_THRESHOLD=3`（`app_config.h:80`）后上报 `MOTOR_STATUS_SENSOR_ERROR`。

### 7.1 角度窗口（`app_config.h:50-57`）

```
ANGLE_CALIB_MIN_DEG = 0.0°      标定原始下限
ANGLE_CALIB_MAX_DEG = 75.0°     标定原始上限
ANGLE_LIMIT_MARGIN_REV_DEG = 1.5°   反向安全余量
ANGLE_LIMIT_MARGIN_FWD_DEG = 3.5°   正向安全余量
→ 操作窗口 ANGLE_OP_MIN ≈ 1.5°，ANGLE_OP_MAX ≈ 71.5°
```

---

## 8. 电机控制

### 8.1 控制模式

- **SUB_MODE_SPEED**：开环 PWM。
- **SUB_MODE_POSITION**：PD 闭环到目标角。
- **SUB_MODE_TIMED**：在指定毫秒内到达目标角（按时间约束规划轨迹）。

### 8.2 PD 控制器 + 速度前馈

`motor_controller.c` 输出：

```c
output = kp * error + kd * derivative + TRAJ_VEL_FF_GAIN * profile_velocity;
```

参数（`app_config.h:65-79`）：

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `PD_KP_DEFAULT` | 500.0 | 比例增益 |
| `PD_KD_DEFAULT` | 50.0 | 微分增益（误差一阶差分，无滤波） |
| `TRAJ_VEL_FF_GAIN` | 8.0 | 速度前馈系数 |
| `TRAJ_MAX_VEL_DPS` | 120.0 | 轨迹最大速度（度/秒） |
| `TRAJ_MAX_ACCEL_DPS2` | 360.0 | 轨迹最大加速度（度/秒²） |
| `DEFAULT_MIN_PWM` | 3500 | 起步最小 PWM（克服静摩擦，占 10000 的 35%) |
| `POSITION_TOLERANCE` | 1.5° | 到位容差 |
| `POSITION_ARRIVE_DEADBAND` | 0.3° | 到位死区 |

起步阶段（`app_config.h:72-74`）：`STARTUP_INITIAL_PWM=2500`，阶段时长 `STARTUP_PHASE_MS=300`，步进 `STARTUP_PWM_STEP=200`。

### 8.3 PWM 生成

`board_driver.c`：TIM3_CH4（PB1），5 kHz（`BOARD_PWM_FREQUENCY_HZ`）。`PH`(PB0) 为方向位，占空比按 `pwm / PWM_SPEED_LIMIT(10000)` 映射到定时器计数。

---

## 9. 保护机制

### 9.1 角度冻结堵转检测（主保护）

`motor_controller.c`：比较相邻周期角度变化 `|now - last|` 与阈值。

| 参数 | 值 | 说明 |
|------|----|----|
| `STALL_DETECT_CYCLES` | 200（×10 ms = 2 s） | 正常运行堵转判定周期数 |
| `STALL_DETECT_CYCLES_STARTUP` | 300（3 s） | 起步阶段判定周期数 |
| `STALL_SPEED_THRESH` | 0.2 dps | 正常运行角度变化阈值 |
| `STALL_SPEED_THRESH_STARTUP` | 0.1 dps | 起步阶段阈值 |

角度冻结超过周期数且位置误差仍大于容差 → 锁存 `MOTOR_FAULT_STALL`。

### 9.2 电流保护（粗粒度后备）

`control_protection.c`（`app_config.h:118-131`）：

- 过流：≥ `OVERCURRENT_LIMIT_MA`(1000 mA) 持续 `OVERCURRENT_TRIP_MS`(200 ms)。
- 堵转电流：≥ `STALL_CURRENT_LIMIT_MA`(800 mA) + 角度冻结，持续 `STALL_CURRENT_TRIP_MS`(500 ms)。
- 仅在**非标定**期间生效。

> **硬件结论（2026-06）**：本蜗杆电机正常运行/加速电流峰值 < 0.8 A，与堵转电流（~0.7–0.8 A）重叠，**不存在**既能在真堵转触发、又不在正常运动误触发的电流阈值。因此**角度冻结堵转是主保护**，电流限值仅作粗粒度过流后备，保持规格书 V1.4 值。

### 9.3 状态与故障码

| 状态码（`app_config.h:106-110`） | 值 | 故障码（`:112-116`） | 值 |
|------|----|------|----|
| `MOTOR_STATUS_IDLE` | 0 | `MOTOR_FAULT_NONE` | 0 |
| `MOTOR_STATUS_RUNNING` | 1 | `MOTOR_FAULT_STALL` | 1 |
| `MOTOR_STATUS_ARRIVED` | 2 | `MOTOR_FAULT_TIMEOUT` | 2 |
| `MOTOR_STATUS_ERROR` | 3 | `MOTOR_FAULT_SENSOR` | 3 |
| `MOTOR_STATUS_SENSOR_ERROR` | 4 | `MOTOR_FAULT_OVERCURRENT` | 4 |

故障锁存并经 CAN 反馈上报，需 e-stop/清故障后恢复。

---

## 10. 自动标定

通过端到端机械限位扫描，建立原始编码器角 → 操作窗口的映射，存入最后 1 KB Flash（CRC 校验）。触发：开机若无有效标定即运行；或任意时刻经 CAN `CONFIG ext_cmd=0xA5`（可广播 `target_id=0` 让所有节点同时重标定）。ESP32 主控在收到 `CALIB` / `{"action":"calibrate"}` 时下发，并把各节点的限位/结果事件帧转成 JSON 回传。

### 10.1 标定状态机（`main.c`，参数见 `app_config.h:59-63`）

```
IDLE
 └─(0xA5 / UART CALIB)→ 紧急停 + 清角度映射 → FORWARD_SETTLE (pwm=3000)
      FORWARD_SETTLE   正向驱动，稳定 CALIBRATION_SETTLE_CYCLES=30 周期(300 ms)
      FORWARD_SEARCH   继续正向，编码器稳定 CALIBRATION_STABLE_CYCLES=80 周期(800 ms)
                       → 记录 raw_at_max_deg
      REVERSE_SETTLE   反向，稳定 30 周期
      REVERSE_SEARCH   继续反向，稳定 → 记录 raw_at_min_deg
      DONE             计算跨度 → 存 Flash @0x0801FC00 → 发 0xA6 结果事件 → IDLE
      (超时/错误)      CalibrationFail → IDLE → 发错误事件
```

稳定判据：编码器原始计数变化 < `CALIBRATION_RAW_STABLE_THRESHOLD=2` 计数；超时上限 `CALIBRATION_MAX_CYCLES=1200` 周期。

### 10.2 标定存储

`calib_storage.h` 结构存于 `0x0801FC00`，含 `raw_at_min_deg`/`raw_at_max_deg`/`mapped_min_deg`/`mapped_max_deg` + CRC32（多项式 0xEDB88320）。该页在 app/引导器升级时均不擦除；CRC 失败则下次开机重新标定。

---

## 11. 固件升级（OTA over CAN）

整套固件可经 CAN 现场升级，分两个阶段（详见 [FIRMWARE_OVER_CAN.md](FIRMWARE_OVER_CAN.md)）：

| 阶段 | 目标区 | 写入方 | 触发 |
|------|--------|--------|------|
| **A（app）** | 0x08004000–0x0801FBFF（111 KB） | 引导器 | `CONFIG ext_cmd=0xB0` 软复位进引导器 |
| **B（引导器）** | 0x08000000–0x08003FFF（16 KB） | 运行态 app | `CONFIG ext_cmd=0xB2` → `bootloader_update.c` |

引导器**不能改写自身**，引导区由 app 写；app 区由引导器写。标定页全程保留。

### 11.1 CAN 线缆协议（`common/ota_protocol.h`）

主机→主控走 XMODEM-1K（UART），主控桥接为 CAN 帧（`0x7DD`下行 / `0x7DE`上行）：

```c
#define OTA_OP_START 0xA0   /* [1]=node [2..5]=size LE32 */
#define OTA_OP_DATA  0xA1   /* [1]=seq8 [2..7]=≤6 字节负载 */
#define OTA_OP_END   0xA2   /* [1..4]=crc32 LE32 */
#define OTA_OP_GO    0xA3   /* 提交并跳转 */
#define OTA_OP_PING  0xA4   /* [1]=node */
#define OTA_ST_ACK   0x50   /* [1]=op [2]=next_seq */
#define OTA_ST_NAK   0x51   /* [1]=op [2]=err [3]=expected_seq */
#define OTA_ST_DONE  0x53   /* 传输成功 */
```

- **停等协议**：主控每发 1 个 DATA 帧，等 ACK 再发下一帧。
- **8 位滚动序号**：检测并忽略重复帧。
- **CRC32**：END 时整体校验，多项式 0xEDB88320；不匹配则重新 START（重擦除）。
- Flash 后端按 1 KB 页擦除、32 位字对齐写入（`FMC_ErasePage` / `FMC_ProgramWord`，前后 `FMC_Unlock`/`Lock`）。

### 11.2 引导器启动决策（`bl_main.c`）

1. 读 `BKP_DR1`，若为 `0xB007`（app 请求停留）→ 留在引导器。
2. 否则检查 app 复位向量（`0x08004000`：栈指针在 RAM 范围、PC 合法）→ 监听 ~300 ms OTA。
3. 否则跳转到 app。

> **风险提示**：阶段 B（升级引导器）有掉电变砖风险，且尚未硬件验证；阶段 A（升级 app）已在 6 节点上硬件验证。基准台上从机请用 SWD 刷写而非 OTA（可复现的 "block 8" OTA 卡墙问题，host ACK 超时已调到 3 s、UART 环形缓冲扩到 4 KB，复测待定）。

---

## 12. 主程序流程

### 12.1 启动序列（`main.c`）

```
SystemClockConfig()   HSE 8 MHz → PLL 72 MHz
NodeIdInit()          读芯片 UID，state=UNSET
BoardGpioInit()       电机/CAN/I²C/LED/UART 引脚
BoardCanInit()        CAN 50 kbps，过滤主控指令 + 枚举帧
BoardPwmInit()        TIM3_CH4 @ 5 kHz
Mt6701Init()          I²C 软件初始化
CalibStorageLoad()    从 Flash 载入角度映射（或标记无效）
motor_ctrl_init()     设 PD 增益、清故障
SystemStateSet(STOPPED)
```

### 12.2 主控制循环（10 ms 周期）

```
1. CanServicePoll()                       处理枚举应答
2. while CanServiceReceiveCommand(&cmd)    排空 RX FIFO
       ProcessCanCommand(&cmd)             分发 QUERY/CONTROL/CONFIG/ESTOP
3. nowAngle = motor_ctrl_get_angle()       读 MT6701，更新读错计数
4. if 标定中: CalibrationUpdate()          推进标定状态机
5. ControlProtectionUpdate(curMa, angle)   过流/堵转电流检测（非标定时）
6. if 故障: motor_ctrl_force_fault()
7. motor_ctrl_update(&s_motor, nowAngle)   PD 闭环 + 角度冻结堵转 + 到位判定
8. if 状态变化: CanServiceSendFeedback()   反馈主控
9. 上报计时到 report_ms → CanServiceSendFeedback()
```

时序常量：`CONTROL_LOOP_MS=10`、`DEFAULT_REPORT_MS=1000`、`DEFAULT_TIMEOUT_MS=6000`（`app_config.h:44-46`）。

---

## 13. 构建与烧录

完整工具链见 [DEV_ENV.md](../motor_control_apm32/docs/DEV_ENV.md)。

### 13.1 GCC + CMake（推荐 CLI/CI）

```bash
conda env create -f environment.yml && conda activate apm32-dev
./motor_control_apm32/tools/bootstrap_macos.sh        # 一次性：arm-none-eabi-gcc / openocd / stm32flash

cmake -S motor_control_apm32/app -B motor_control_apm32/app/build-gcc \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build motor_control_apm32/app/build-gcc
```

可选开关：`-DWITH_BOOTLOADER=ON|OFF`（默认 ON，链接到 0x08004000）、`-DBUILD_TEST_FIRMWARE=ON`（加入 UART 命令行）。Keil 工程：`app/Project/DC_Motor_APM32.uvprojx`（遗留）。

### 13.2 烧录（SWD）

首次安装需同时刷引导器 + app：

```bash
./motor_control_apm32/tools/flash_bootloader_and_app.command   # bl@0x08000000 + app@0x08004000
```

之后 app 可经 CAN 现场升级（见 [FLASHING_ALL_BOARDS_OVER_CAN.md](FLASHING_ALL_BOARDS_OVER_CAN.md)）。

其他工具脚本（`motor_control_apm32/tools/`）：`flash_and_monitor.command`（构建+刷+监视）、`probe_and_flash.command`（用 AIRCR 软复位，绕过未接 NRST）、`start_openocd.command`、`monitor_uart.command`。

> **NRST 注意**：6 针 SWD/UART 排针**未引出 NRST**，OpenOCD 的 `program`/`reset halt` 无法 reset-halt。`probe_and_flash.command` 用 `SYSRESETREQ`（AIRCR `0xE000ED0C`）软复位规避，日志里的 `Error: BUG: can't assert SRST` 是无害的。`stm32flash` 的 UART ISP 在此排针上**无法工作**（无 NRST 脉冲进入芯片自带 bootloader）。

---

## 14. 测试（HIL）

构建测试固件（含 UART 命令行）→ 刷写 → 跑 pytest。完整指南见 [TESTING.md](../motor_control_apm32/docs/TESTING.md)。

```bash
cmake -S motor_control_apm32/app -B motor_control_apm32/app/build-test \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DBUILD_TEST_FIRMWARE=ON
cmake --build motor_control_apm32/app/build-test

cd tests/integration/hil_motor
APM32_PORT=/dev/cu.wchusbserial* pytest . -m "smoke or can or motion"   # motion 会驱动电机
pytest . -s -m manual                                                   # 交互式堵转测试
```

测试分层（`tests/README.md`）：`host/`（C 单元测试，无硬件）、`integration/`（HIL pytest：`hil_motor` + `hil_master`）、`python/`（BLE CLI 工具）、`web/`、`ios/`。

---

# 第二部分 · ESP32-C3 主控/网关固件

> 适用对象：ESP32-C3 BLE/CAN 网关固件（`ble_esp32/`）
> 构建框架：ESP-IDF 6.0.1

---

## 15. 主控概述

`ble_esp32/` 是 **ESP32-C3-MINI-1-H4**（RISC-V，4 MB Flash，原生 USB）上的 BLE/CAN 网关固件，**无本地电机、无 MT6701**，是纯监管/转发角色。职责：

- 经 **BLE（NUS 协议）+ UART0（115200 8N1）**接收 iOS/Web 主机指令；
- 校验后经 **CAN（50 kbps）**转发给 APM32 从机；
- 聚合从机反馈，以 **JSON** 同时回传 BLE 与 UART；
- 桥接固件 OTA（主机 UART 的 XMODEM-1K ↔ 从机引导器 CAN 帧）；
- 驱动本地 UI：1 颗板载 WS2816C 状态灯 + 2 条外接 WS2812 灯带 + 3 个按键。

> **C3-MINI-1 注意**：GPIO11–17 绑定到内部 SPI Flash，**不可用作 I/O**。

### 15.1 关键指标

| 项目 | 取值 | 来源 |
|------|------|------|
| 芯片 | ESP32-C3-MINI-1-H4 | `board_config.h:8` |
| ESP-IDF | 6.0.1 | `sdkconfig` |
| CAN | TX=IO7、RX=IO6、50 kbps | `board_config.h:24,27`、`hal_can_esp32.c` |
| UART | UART0，115200 8N1，RX 环 4 KB | `board_config.h:17`、`hal_uart_esp32.c` |
| BLE 设备名 | `"VeryFun BLE"` | `sdkconfig` |
| BLE 服务/特征 | 0xFFE0 / TX 0xFFE1（Notify）/ RX 0xFFE2（Write） | `hal_ble_esp32.c:37-39` |
| 控制循环 | 10 ms | `app_config.h:80` |
| 状态灯 | WS2816C @ IO0（SPI2_HOST 后端） | `board_config.h:45,48` |
| 灯带 | 2×WS2812，6 灯/条，IO4(RMT1)/IO5(RMT2) | `board_config.h:75,78,81` |
| 按键 | BUT1=IO3、BUT2=IO10、BOOT=IO9（低有效上拉） | `board_config.h:55,58,68` |

---

## 16. 三层架构

代码按 **config / hal / app** 三层组织，便于移植到其他芯片（替换 HAL 实现，保留 app 与 `hal_*.h` 接口）：

```
config/   board_config.h（引脚/外设参数）、app_config.h（控制常量/CAN ID）
   │
app/      与芯片无关的应用逻辑
   │  gateway · ble_message · buttons · indicator · lightshow
   │  height_map · config_mgr · enum_logic · enum_manager · ota
   │  （调用 hal_* 接口）
hal/      硬件抽象接口 hal_*.h  +  ESP32 实现 hal_*_esp32.c
          NimBLE / TWAI / UART / led_strip(RMT,SPI) / GPIO / NVS / timer
   │
main.c    启动初始化、各任务、10 ms 主循环
```

### 16.1 源文件清单

**app/（应用逻辑）：**

| 文件 | 职责 |
|------|------|
| `gateway.c/.h` | 指令解析、电机队列顺序执行、CAN 收发、标定/枚举处理（核心） |
| `ble_message.c/.h` | JSON 双通道发送（同时发 UART0 + BLE），256 B 内部缓冲 |
| `buttons.c/.h` | 3 按键去抖与按下/长按检测（BOOT 长按 1.5 s 触发全总线标定） |
| `indicator.c/.h` | 板载状态灯颜色/闪烁状态机（红=错误、蓝=收令、绿=CAN 活动、闪=标定中） |
| `lightshow.c/.h` | 2 条灯带各自 5 种模式（OFF→SOLID→BLINK→BREATHE→RAINBOW） |
| `height_map.c/.h` | 角度 ↔ 高度（0–254）正弦映射（操作窗口 1.5°–71.5°） |
| `config_mgr.c/.h` | 运行时配置持久化（NVS），开机加载，CFG 命令后重广播给从机 |
| `enum_logic.c/.h` | 纯枚举逻辑（可在主机端单测）：折叠 ACK 观测、检测冲突/缺失、输出 ASSIGN |
| `enum_manager.c/.h` | 枚举驱动：周期发 POLL、收 ACK、调用 logic、广播 ASSIGN |
| `ota.c/.h` | XMODEM-1K（主机 UART）→ CAN 引导器（0x7DD/0x7DE）桥接 |

**hal/（硬件抽象 + ESP32 实现）：**

| 文件 | 职责 |
|------|------|
| `hal_ble_esp32.c` | NimBLE GATT 服务（NUS UUID），MTU 512，单连接 |
| `hal_can_esp32.c` | TWAI 驱动（50 kbps），总线脱离恢复，收发计数 |
| `hal_uart_esp32.c` | UART0 115200，4 KB RX 环（容纳 4× XMODEM-1K 包供 OTA 重传） |
| `hal_led_esp32.c` | 板载 WS2816C（SPI2 后端，避让灯带的 RMT 通道），GRB |
| `hal_strip_esp32.c` | 2 条 WS2812（RMT @ 10 MHz，48 mem_block_symbols） |
| `hal_button_esp32.c` | GPIO 输入轮询（低有效，软件去抖） |
| `hal_storage_esp32.c` | NVS 键值存储 |
| `hal_system_esp32.c` | 延时、运行时间、tick |

`main.c` 任务：`uart_rx_task`（按行累积主机命令 → `gateway_process_line()`）、`ble_rx_callback`（BLE 写累积到换行触发）、`diagnostics_task`（每 1 s 打印 SYS/BLE/CAN 状态，OTA 期间静默）、主循环（10 ms：CAN 健康检查 → 排空 RX → 电机队列推进 → indicator/button/lightshow tick → 周期上报）。

---

## 17. BLE 接口（NimBLE GATT Server）

主控是 BLE 外设（GATT Server），采用 **Nordic UART Service（NUS）**确保 iOS 兼容（`hal_ble_esp32.c`）：

| 项 | 值 |
|----|----|
| 设备名 | `"VeryFun BLE"` |
| 主服务 UUID | `0xFFE0` |
| TX 特征 `0xFFE1` | NOTIFY（主控 → 主机） |
| RX 特征 `0xFFE2` | WRITE / WRITE_NO_RSP（主机 → 主控） |
| MTU | 512 字节 |
| 最大连接 | 1（断开后自动重新广播） |

数据流：主机写 RX 特征 → `ble_rx_callback` 累积到换行 → `gateway_process_line()`；主控经 `ble_message_send()` → TX 特征 Notify 回传。

> 初始化健壮性：BLE 前的外设初始化被设为非致命，确保 BLE 始终能起来（避免"扫不到 VeryFun BLE"）。

---

## 18. CAN/TWAI 与帧映射

**引脚/波特率**：TX=IO7、RX=IO6，`TWAI_TIMING_CONFIG_50KBITS()`，TX 队列 20、RX 队列 50（`board_config.h`、`hal_can_esp32.c`）。健康管理：总线脱离自动恢复（`twai_initiate_recovery()`），维护 TEC/REC 与 tx_ok/tx_fail/rx_count 计数供诊断。

主控发出的帧统一用 `gateway_can_send_checked(id, data, len, retries, tag)`，失败会以 JSON 报错。下表为主控**主动发送**到 `MASTER_CAN_ID(0x000)` 的帧（`data[0]` 为命令字）：

| 命令 | `data[0]` | 负载 | 来源 |
|------|-----------|------|------|
| 运动（每电机） | `0x05` | `[1]`=motor_id，`[2:3]`=pos_raw(大端，角度按 0–75° 归一到 0–65535)，`[4:5]`=speed(大端) | `gateway.c:601-612` |
| 配置广播 | `0x02` | `[2:3]`=min_pwm，`[6]`=timeout_s，`[7]`=report_s | `gateway.c:291-309` |
| 标定广播 | `0x02` | `[4]`=`CAN_CONFIG_CMD_CALIBRATE(0xA5)` | `gateway.c:168-172` |
| 紧急停 | `0x03` | — | `gateway.c:788-791` |

> 注：从机侧基本模式定义见第 5.3 节（QUERY/CONTROL/CONFIG/ESTOP = 0x00–0x03）。运动帧的 `data[0]=0x05` 是主控为"按位置运动到目标"约定的命令字，由从机的位置控制路径执行。

主控**接收并解析**的帧（`gateway_can_rx_handler`）：

| ID | 含义 | 处理 |
|----|------|------|
| `0x001`–`0x006` | 从机反馈：`data[0]>>5`=状态位、位置 | 转 JSON `{"motor":"DC","id":N,"status":...,"height":...}` |
| `0x7E1` | `ENUM_ACK`[id,uid32] | `enum_manager_on_ack()` |
| `0x100+id` 事件 | 标定限位 `0xA7` / 结果 `0xA6` | 转 JSON 标定事件 |
| `0x7DE` | OTA 响应（ACK/NAK/PONG/DONE） | OTA 状态机 |

---

## 19. 主机命令集

主机经 UART/BLE 发送文本行，由 `gateway_process_line()`（`gateway.c:881-937`）分发：

| 命令 | 格式 | 效果 / CAN 映射 |
|------|------|-----------------|
| 运动 | `timestamp,h1,h2,h3,h4,h5,h6[,limit]`（CSV 高度 0–254） | 校验高度范围与相邻差，按序入队，逐个发运动帧（`data[0]=0x05`） |
| 紧急停 | `{"action":"estop"}` | 清队列 + 广播 ESTOP（`0x03`） |
| 查询 | `{"action":"query"}` | 上报网关状态并触发从机查询 |
| 标定 | `CALIB` / `{"action":"calibration"}` | 广播 `CONFIG+0xA5`，收集限位/结果事件 |
| 配置 | `CFG,max_diff,delay,min_pwm,timeout,report[,motor_start_delay]` | 存 NVS，广播配置帧给从机 |
| OTA（app） | `OTA,node,size,crc32hex` + XMODEM-1K | 重启从机进引导器，桥接二进制刷 app 区 |
| OTA（引导器） | `OTABL,node,size,crc32hex` + XMODEM-1K | 运行态 app 自刷引导区（有变砖风险） |

**电机队列**（`gateway.c:577-685`）：顺序执行，电机间等待 `motor_start_delay`（默认 800 ms）；遇堵转/超时跳过该电机并发 `queue_skip`/`queue_timeout` 事件。

**运行时配置**（`config_mgr`，存 NVS）：`max_diff`(相邻高度差上限,默认 20.0)、`async_delay`、`min_pwm`(默认 3500)、`timeout_s`(默认 6)、`report_s`(默认 1)、`motor_start_delay`(默认 800)。

---

## 20. 主机上报协议（JSON）

所有上报经 `ble_message_send()` **同时**发往 UART0 与 BLE。`id=0` 表示网关自身，`id=1–6` 为从机。完整 Schema 见 [HOST_REPORTING_PROTOCOL.md](HOST_REPORTING_PROTOCOL.md)。典型消息：

```json
// 周期状态（每 report_s 秒）
{"motor":"DC", "id":0, "status":"gateway_alive"}
// 电机反馈
{"motor":"DC", "id":1, "status":"running", "height":120}
// 队列调度
{"motor":"DC", "status":"queue_start", "id":2, "target":230.00}
{"motor":"DC", "status":"queue_skip", "id":3, "msg":"Motor stalled"}
{"motor":"DC", "status":"queue_complete", "msg":"All motors completed"}
// 标定事件
{"motor":"DC", "id":1, "status":"calibration_limit", "direction":"forward", "raw_angle":75.00, "raw_count":1234}
{"motor":"DC", "id":1, "status":"calibrated", "reverse_raw":0.50, "forward_raw":74.80, "raw_span":74.30}
// 错误
{"motor":"DC", "status":"error", "msg":"CAN bus-off, recovering"}
```

电机状态取值：`running` / `arrived` / `standby` / `error` / `sensor_error`。

---

## 21. 节点 ID 枚举（主控侧）

与第 6 节（从机侧）配对。主控用 `enum_manager` 驱动，纯逻辑在 `enum_logic`（可在主机端单测，`test_enum_logic` 41/41 通过）：

1. 广播 **`ENUM_POLL`（0x7E3）** 点名（空帧）。
2. 从机回 **`ENUM_ACK`（0x7E1）** `[id, uid32]`。
3. `enum_logic` 折叠观测：检测**冲突**（多个 UID 占同一 id → 随机保留一个、其余重定位）与**缺失**（连续若干周期无 ACK → 释放 id）。
4. 对每个冲突广播 **`ENUM_ASSIGN`（0x7E2）** `[目标 id, 目标 uid32]`。
5. 全部就绪后约 1 Hz 巡检；OTA/标定期间暂停。

该方案与上电顺序无关，对 OTA 软重启鲁棒。已硬件验证 1–6 号干净枚举。

---

## 22. OTA 桥接（主控侧）

主机经 UART 走 **XMODEM-1K**，主控桥接为从机引导器的 CAN 帧（`0x7DD`下行 / `0x7DE`上行，`ota.c`）：

1. 主机发 `OTA,node,size,crc32hex`。
2. 主控经 `CONFIG 0xB0` 重启目标进引导器，等 **PING(0xA4)→PONG(0x52)**。
3. **START(0xA0)**：通告大小、擦除区域 → 等 ACK。
4. XMODEM 接收循环：每收一个 1K 包，拆成 6 字节/帧的 **DATA(0xA1)** 经 CAN 转发，停等重传。
5. **END(0xA2)**：CRC32 校验。**GO(0xA3)**：跳转运行。
6. XMODEM 期间**只经 BLE 报进度**（UART 打印会污染二进制流）；`ota_is_active()` 暂停主循环与诊断任务以保护 CAN RX 队列。

`OTABL`（`CONFIG 0xB2`）变体：app 自身接收并写引导区（**掉电变砖风险，仅 SWD 可恢复，尚未硬件验证**）。

---

## 23. 本地 UI

**状态灯**（板载单颗 WS2816C @ IO0，SPI 后端）：红=错误(10 tick)、绿=CAN 活动(3 tick)、蓝=收令(5 tick)、闪烁=标定中(~2 Hz)。

**灯带**（2 条 WS2812，6 灯/条，RMT 后端）：Strip0(IO4) 由 BUT1 切换、Strip1(IO5) 由 BUT2 切换；模式循环 OFF→SOLID→BLINK→BREATHE→RAINBOW。

**按键**（低有效上拉）：BUT1(IO3) 切 Strip0、BUT2(IO10) 切 Strip1、BOOT(IO9) **长按 1.5 s → 触发全总线标定**（IO9 是 C3 的 strapping/BOOT 脚，复位时须为高，之后可作普通输入）。

---

## 24. 构建与烧录（ESP32）

```bash
cd ble_esp32
idf.py set-target esp32c3        # 首次
idf.py build
idf.py flash monitor
```

依赖 `espressif/led_strip ^3.0.0`（`idf_component.yml`），使用 ESP-IDF 6.0 默认分区表（仓库内无自定义 .csv）。

> **下载模式（CH340，无自动复位）**：板上 CH340 仅 TX/RX/GND，刷写前须**手动进下载模式**：按住 **BOOT(IO9)** → 点按 **RST** → 松开 BOOT。普通复位后串口观测正常。
> **460800 卡死**：macOS WCH 驱动在 460800 esptool 刷写后会 0 字节读，需 USB 重插；**用 115200 刷**。台面上可能有两个 CH340 口，选新出现的那个。

---

## 25. 测试（ESP32 相关）

- 纯逻辑单测（无硬件）：`tests/host/` 下含 `enum_logic` 等 C 单测（如 `test_enum_logic` 41/41）。
- HIL：`tests/integration/` 含 `hil_motor`/`hil_master` 主控/从机联合脚本；`tests/python/ble_test.py` 为 BLE CLI 工具。
- Web/iOS：`tests/web/`、`tests/ios/`（SwiftUI BLE app），与 NUS 设备 `"VeryFun BLE"` 对接。

---

## 26. 系统交接与上电自检

> 本节由原 `交接规格书.md` 合并而来，并逐项与当前代码核对；原文中已过时的描述（固定 `MY_MOTOR_ID=1`、需手动改 ID、ESP32-S3 从机参考、主控旧引脚 GPIO4/5+MT6701）已剔除。

### 26.1 上电自检流程

1. **硬件检查**：CANH/CANL 接线、两端 120 Ω 终端电阻、各板共地、电机电源、MT6701 磁铁位置与气隙。
2. **节点枚举**：上电后各 APM32 由 ESP32 主控驱动枚举，自动获得 1–6 号 ID（**无需手动改 ID**）；未分配（UNSET）节点不响应电机指令。机制见 [§6](#6-节点-id-枚举主控驱动) / [§21](#21-节点-id-枚举主控侧)。
3. **连接主控**：浏览器打开 `tests/web/web_ble_test.html`，连接 BLE 设备 `VeryFun BLE`。
4. **查询**：发 `{"action":"query"}`，确认网关（`id:0`）与各从机（`id:1–6`）都有 JSON 反馈。
5. **标定**：首次使用或无有效标定时先标定（主机 `CALIB` / `{"action":"calibrate"}`，或长按主控 BOOT 键 1.5 s 触发全总线标定）。观察各节点上报 forward/reverse 限位事件与 `calibrated` 结果。**标定是开环驱动到机械硬限位，首次必须人工看护，异常随时急停。**
6. **联动**：发全 `50%` 高度，确认队列 `queue_start → arrived → queue_complete`。
7. **极限留白**：测 `0%` / `100%`，确认软件留白不会撞机械极限（操作窗口 1.5°–71.5°）。
8. **急停**：运动中点急停，确认电机停止并上报 `estop_triggered`。
9. **持久化**：改 `CFG` 后重启网关，确认主控 NVS 配置持久化；标定后给从机断电重启，确认从机从 Flash 重新加载标定映射（`calib_ok` 仍为 1）。

### 26.2 交接备注（已与代码核对）

- **对外接口是高度值 `0–254`（`-1`=忽略该电机），不是角度**。相邻限幅比较的也是高度值。角度↔高度由主控 `height_map` 正弦映射（操作窗口 1.5°–71.5°）。旧文档里的"角度命令"描述不再适用。
- **当前为顺序队列**：同一时间只启动一个电机（电机间隔 `motor_start_delay`，默认 800 ms），不是 6 电机并行。如需并行动作，必须重新评估电源峰值与机械干涉。
- **APM32 Flash 只持久化标定映射**（`raw_at_min_deg`/`raw_at_max_deg`/`mapped_min_deg`/`mapped_max_deg` + CRC32，见 [§10.2](#102-标定存储)）。`min_pwm`/`timeout_s`/`report_s` **不存 APM32 Flash**——每次上电由主控经 CONFIG 帧下发；主控侧用 NVS（`config_mgr`）持久化这些参数。
- **节点 ID 不再固定、不存 Flash**：每次上电由主控驱动枚举（[§6](#6-节点-id-枚举主控驱动)）。`MY_MOTOR_ID=1` 仅作引导器在 app 从未运行时的回退值。
- **CAN 字节序混用**（`can_service.c`）：控制/配置帧与常规反馈帧里的位置、速度、PWM 为**大端**；标定限位（`0xA7`）/结果（`0xA6`）事件里的原始角（int32 ×100）与跨度（uint16 ×100）为**小端**。改协议时主控、从机、测试三处都要同步。
- **首次上电且 Flash 无有效标定时会自动开机标定**（`main.c` 的 `needBootCalib` 分支）。

---

## 27. 参考宏速查（跨两部分）

```c
/* ---- CAN ID（两侧一致）---- */
MASTER_CAN_ID           0x000   /* 主控→总线：电机指令 */
/* 0x001-0x006  从机反馈   0x100+id  从机事件 */
CAN_STD_ID_ENUM_OFFER   0x7E0   CAN_STD_ID_ENUM_ACK    0x7E1
CAN_STD_ID_ENUM_ASSIGN  0x7E2   CAN_STD_ID_ENUM_POLL   0x7E3
OTA_CAN_ID_REQ          0x7DD   OTA_CAN_ID_RESP        0x7DE

/* ---- 基本模式 / 命令字 ---- */
CAN_CMD_QUERY 0x00  CAN_CMD_CONTROL 0x01  CAN_CMD_CONFIG 0x02  CAN_CMD_ESTOP 0x03
/* 主控运动帧命令字 data[0]=0x05 */
CAN_CONFIG_CMD_CALIBRATE 0xA5  CAN_EVENT_CMD_CALIBRATION_RESULT 0xA6
CAN_EVENT_CMD_CALIBRATION_LIMIT 0xA7
CAN_CONFIG_CMD_REBOOT_BOOTLOADER 0xB0  CAN_CONFIG_CMD_UPDATE_BOOTLOADER 0xB2

/* ---- OTA 操作码 ---- */
OP:  START 0xA0  DATA 0xA1  END 0xA2  GO 0xA3  PING 0xA4
ST:  ACK 0x50  NAK 0x51  PONG 0x52  DONE 0x53

/* ---- APM32 地址 ---- */
UID  0x1FFFF7E8 / 0x1FFFF7EC / 0x1FFFF7F0
OTA_APP_BASE 0x08004000   OTA_CALIB_BASE 0x0801FC00   OTA_BKP_MAGIC 0xB007

/* ---- ESP32 BLE / 引脚 ---- */
设备名 "VeryFun BLE"   服务 0xFFE0   TX 0xFFE1(Notify)   RX 0xFFE2(Write)
CAN TX=IO7 RX=IO6   UART0 115200   LED=IO0   STRIP IO4/IO5   BUT IO3/IO10/BOOT IO9
```

---

*本文档由代码（`c9309fe`）逐项核对生成。如代码与本文不一致，以源文件为准：APM32 侧 `motor_control_apm32/app/Include/app_config.h`、`board_config.h`、`common/ota_layout.h`；ESP32 侧 `ble_esp32/main/config/{app_config.h,board_config.h}`、`main/app/gateway.c`、`main/hal/hal_*_esp32.c`。*
