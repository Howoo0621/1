# DC Motor CAN Controller

基于 CAN 总线的直流电机控制器固件，采用 HAL + APP 双层解耦架构，支持跨平台移植。

当前平台：**ESP32-S3** (ESP-IDF)

## 功能特性

- **CAN 总线通信** — 50Kbps，支持查询/控制/配置/急停四种帧类型
- **三种运动模式**
  - 速度模式：直接 PWM 开环控制
  - 位置模式：PD 闭环控制到目标角度
  - 时间约束位置模式：在指定时间内匀速到达目标角度
- **保护机制** — 堵转检测 (1.5s)、超时保护 (可配置)、Bus-Off 自动恢复
- **WS2812 指示灯** — 收到有效 CAN 指令时绿色闪烁
- **运行时参数配置** — 通过 CAN 配置帧动态调整死区 PWM、超时时间、上报间隔

## 目录结构

```
main/
├── hal/                          # HAL 层 — 硬件抽象接口
│   ├── hal_pwm.h                 # PWM 双通道驱动接口
│   ├── hal_adc.h                 # ADC 电压读取接口
│   ├── hal_can.h                 # CAN 总线收发接口
│   ├── hal_led.h                 # 状态指示灯接口
│   ├── hal_os.h                  # OS 抽象（延时/时间）
│   └── esp32/                    # ESP32 平台具体实现
│       ├── hal_pwm_esp32.c       #   MCPWM 5kHz 双通道驱动
│       ├── hal_adc_esp32.c       #   ADC Oneshot + 线性校准
│       ├── hal_can_esp32.c       #   TWAI 50Kbps 驱动
│       ├── hal_led_esp32.c       #   WS2812 RMT 驱动
│       └── hal_os_esp32.c        #   FreeRTOS 延时/节拍封装
├── app/                          # APP 层 — 业务逻辑（平台无关）
│   ├── app_config.h              # 全局配置（引脚/传感器/算法参数）
│   ├── motor_controller.h/.c     # 电机控制器（PD闭环/堵转/超时）
│   ├── can_protocol.h/.c         # CAN 协议解析与反馈帧组装
│   └── app_main.c                # 主循环入口
└── CMakeLists.txt                # ESP-IDF 构建配置
```

## 架构设计

```
┌─────────────────────────────────────────────────┐
│                  APP 层（平台无关）                │
│                                                 │
│  ┌──────────────┐  ┌──────────────┐             │
│  │ app_config.h │  │  app_main.c  │             │
│  └──────────────┘  └──────┬───────┘             │
│                           │                     │
│  ┌────────────────────────┼───────────────────┐ │
│  │   motor_controller     │   can_protocol    │ │
│  │   (PD控制/堵转/超时)    │  (帧解析/反馈组装) │ │
│  └────────┬───────────────┴───────┬───────────┘ │
├───────────┼───────────────────────┼─────────────┤
│           │      HAL 层（硬件抽象） │             │
│  ┌────────┴────────┐   ┌─────────┴──────────┐  │
│  │ hal_pwm  hal_adc│   │ hal_can  hal_led   │  │
│  │                 │   │         hal_os     │  │
│  └────────┬────────┘   └─────────┬──────────┘  │
├───────────┼───────────────────────┼─────────────┤
│           │     硬件平台实现       │             │
│  ┌────────┴────────────────────────┴──────────┐ │
│  │              esp32/ (当前平台)              │ │
│  │    hal_pwm_esp32  hal_adc_esp32  ...       │ │
│  └────────────────────────────────────────────┘ │
└─────────────────────────────────────────────────┘
```

## CAN 协议说明

### 帧 ID 定义

| ID | 方向 | 说明 |
|---|---|---|
| `0x000` | 主控 → 从机 | 主控下发指令帧 |
| `0x01`~`0xFF` | 从机 → 主控 | 从机反馈帧，ID = 电机编号 |

### 指令帧格式 (主控发送, ID=0x000, 8字节)

| 字节 | 位域 | 说明 |
|---|---|---|
| Byte 0 | `[1:0]` base_mode | `00`查询 / `01`控制 / `10`配置 / `11`急停 |
| Byte 0 | `[4:2]` sub_mode | 控制帧子模式: `0`速度 / `1`位置 / `2`时间约束 |
| Byte 1 | target_id | 目标电机 ID (`0x00`=广播) |
| Byte 2~3 | position / config_pwm | 控制帧: 目标位置 (0~65535 映射 0~360°) / 配置帧: 死区 PWM |
| Byte 4~5 | speed / time | 控制帧: 速度值(模式0/1) 或 时间ms(模式2) |
| Byte 6 | config_timeout | 配置帧: 超时时间 (秒) |
| Byte 7 | config_report | 配置帧: 上报间隔 (秒) |

### 反馈帧格式 (从机发送, ID=电机ID, 8字节)

| 字节 | 位域 | 说明 |
|---|---|---|
| Byte 0 | `[7:5]` status | 状态码: `0`待机 / `1`运行 / `2`到位 / `3`异常 |
| Byte 0 | `[3:2]` sub_mode | 回显当前子模式 |
| Byte 0 | `[1:0]` base_mode | 回显指令类型 |
| Byte 1 | current | 电流 (预留, 填0) |
| Byte 2~3 | position | 实际位置 (0~65535 映射 0~360°) |
| Byte 4~5 | pwm | 实际 PWM 输出 (有符号) |
| Byte 6 | temperature | 温度 (预留, 填0) |
| Byte 7 | voltage | 电压 (预留, 填0) |

## 硬件接线 (默认配置)

| 功能 | GPIO | 说明 |
|---|---|---|
| 电机 A 通道 | GPIO 15 | H桥驱动 PWM-A |
| 电机 B 通道 | GPIO 16 | H桥驱动 PWM-B |
| 角度传感器 | GPIO 7 (ADC1_CH6) | 电位器模拟量输入 |
| CAN TX | GPIO 5 | CAN 收发器 TX |
| CAN RX | GPIO 4 | CAN 收发器 RX |
| WS2812 LED | GPIO 48 | 板载状态指示灯 |

## 关键参数配置

所有可调参数集中在 `app/app_config.h` 中：

| 参数 | 默认值 | 说明 |
|---|---|---|
| `MY_MOTOR_ID` | `0x05` | CAN 总线电机 ID |
| `SENSOR_MV_MAX` | `3137 mV` | 传感器最大电压 |
| `SENSOR_ANGLE_MAX` | `340°` | 最大电压对应角度 |
| `PD_KP_DEFAULT` | `500` | PD 比例系数 |
| `PD_KD_DEFAULT` | `50` | PD 微分系数 |
| `TRAJ_MAX_VEL_DPS` | `120 °/s` | 梯形轨迹最大速度 |
| `TRAJ_MAX_ACCEL_DPS2` | `360 °/s²` | 梯形轨迹最大加速度 |
| `TRAJ_VEL_FF_GAIN` | `8 PWM/(°/s)` | 速度前馈增益，按实测速度误差微调 |
| `POSITION_TOLERANCE` | `1.5°` | 到位判定容差 |
| `DEFAULT_MIN_PWM` | `3500` | 死区补偿最小 PWM |
| `DEFAULT_TIMEOUT_MS` | `6000 ms` | 运动超时保护 |
| `DEFAULT_REPORT_MS` | `1000 ms` | 反馈上报间隔 |

## 移植指南

将本项目移植到新的硬件平台（如 STM32）只需三步：

### 1. 实现 HAL 接口

在 `hal/` 下新建平台目录，实现 5 个 HAL 头文件定义的接口：

```
hal/
├── stm32/                     # 新建 STM32 实现目录
│   ├── hal_pwm_stm32.c        # 用 STM32 TIM 实现 PWM
│   ├── hal_adc_stm32.c        # 用 STM32 HAL_ADC 实现
│   ├── hal_can_stm32.c        # 用 STM32 bxCAN/FDCAN 实现
│   ├── hal_led_stm32.c        # 用 GPIO/SPI 驱动指示灯
│   └── hal_os_stm32.c         # 裸机 SysTick 或 FreeRTOS 封装
```

### 2. 修改配置

更新 `app/app_config.h` 中的引脚号、ADC 通道等平台相关宏定义。

### 3. 更新构建系统

修改 `CMakeLists.txt`（或 Makefile）中的源文件路径，指向新平台的 HAL 实现文件。

APP 层代码 (`motor_controller`、`can_protocol`、`app_main`) 无需任何修改。

## 构建与烧录

```bash
# 设置 ESP-IDF 环境
. $IDF_PATH/export.sh

# 构建
idf.py build

# 烧录并监控串口输出
idf.py -p COMx flash monitor
```

## 依赖

- ESP-IDF >= 4.1.0
- [espressif/led_strip](https://components.espressif.com/components/espressif/led_strip) ^2.0.0


针对不同电机设置的预编译指令

# 为 ID2 编译
idf.py build -DMOTOR_ID=2

# 为 ID4 编译（引脚自动反转为 A=16, B=15）
idf.py build -DMOTOR_ID=4

# 烧录
idf.py -p COMx flash