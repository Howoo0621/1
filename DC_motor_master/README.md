# DC Motor Gateway Controller

基于 ESP-IDF 的直流电机网关控制工程，当前面向 ESP32 实现，电机 PWM 输出已切换为 MCPWM 方案，并已按“配置层 / 硬件抽象层 / 应用层”进行了结构解耦，便于后续扩展蓝牙通信、OTA、多节点协同，以及迁移到其它 MCU 平台。

## 1. 项目目标

本工程主要解决以下问题：

- 将原本单文件的控制逻辑拆分为清晰模块
- 将硬件相关代码与业务逻辑隔离，降低移植成本
- 为后续扩展 BLE、OTA、更多传感器/执行器预留结构空间
- 保留现有功能：
  - UART 接收控制指令
  - CAN/TWAI 分发多电机目标
  - 本地电机 PD 控制
  - MCPWM 电机 PWM 输出
  - 堵转保护、超时保护、相邻角度限位保护
  - 参数持久化存储
  - LED 状态指示

## 2. 当前目录结构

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

## 3. 分层说明

### 3.1 `config/` 配置层

用于集中管理参数。

#### `board_config.h`
板级硬件定义，通常和具体芯片、PCB、引脚绑定，例如：

- 电机 PWM 引脚
- MCPWM 定时器分辨率和周期
- ADC 通道
- CAN TX/RX 引脚
- LED 引脚
- UART 端口
- CAN 队列长度

如果只是换板子、换引脚，优先改这里。

#### `app_config.h`
应用参数定义，与业务逻辑更相关，例如：

- PD 参数 `MOTOR_KP` / `MOTOR_KD`
- 控制周期 `CONTROL_LOOP_MS`
- 允许误差 `MOTOR_ALLOW_ERROR`
- 默认最大速度
- 堵转阈值
- 默认超时时间 `DEFAULT_TIMEOUT_S`
- 默认上报周期 `DEFAULT_REPORT_S`
- 角度命令范围，当前为 `90° ~ 170°`

如果是调控制参数，优先改这里。

---

### 3.2 `hal/` 硬件抽象层

HAL 层只负责“驱动硬件”，不负责业务判断。

当前已拆分为以下模块：

- `hal_motor`：电机 MCPWM 输出
- `hal_sensor`：ADC 角度采样
- `hal_can`：CAN/TWAI 通信
- `hal_uart`：串口接收
- `hal_led`：RGB 指示灯
- `hal_storage`：参数持久化
- `hal_system`：系统延时抽象

这一层是**芯片相关层**。

如果未来从 ESP32 切换到 STM32、GD32、NXP、TI 等平台，主要工作就是：

1. 保留 `.h` 接口不变
2. 重写对应的 `hal_xxx_xxxplatform.c`
3. 应用层 `app/` 尽量不动

例如：

- `hal_can_esp32.c` → `hal_can_stm32.c`
- `hal_uart_esp32.c` → `hal_uart_stm32.c`
- `hal_storage_esp32.c` → `hal_storage_stm32.c`

---

### 3.3 `app/` 应用层

这一层放核心控制逻辑，原则上不应该直接依赖某个芯片 SDK。

#### `motor_ctrl`
负责本地电机控制闭环：

- 目标角度设置
- PD 控制
- 到位判断
- 堵转检测
- 超时保护
- 当前状态输出

#### `gateway`
负责网关协议和指令处理：

- 解析 UART 指令
- 检查时间戳是否过期
- 检查角度合法范围
- 检查相邻电机角度差是否超限
- 下发 CAN 命令给其他电机节点
- 处理急停 / 查询 / 配置指令
- 接收 CAN 回传状态

#### `config_mgr`
负责运行时参数管理：

- `max_diff`
- `async_delay`
- `min_pwm`
- `timeout_s`
- `report_s`

并通过 `hal_storage` 保存到非易失存储。

#### `indicator`
负责 LED 状态闪烁逻辑：

- 错误提示
- 收到命令提示
- 收到 CAN 反馈提示

---

### 3.4 `main.c`

用于做系统装配：

- 初始化各模块
- 创建 UART 接收任务
- 主循环中调度：
  - CAN 总线状态维护
  - CAN 接收处理
  - 电机控制更新
  - 指示灯计时
  - 周期状态上报

`main.c` 应尽量只做“连接各模块”，避免再次演变成大杂烩文件。

## 4. 模块关系

可简化理解为：

```text
UART / CAN / ADC / PWM / NVS / LED
          ↑
         HAL
          ↑
  gateway / motor_ctrl / config_mgr / indicator
          ↑
         main.c
```

也可以理解为：

- `main.c` 负责调度
- `app/` 负责逻辑
- `hal/` 负责硬件
- `config/` 负责参数

## 5. 当前已实现功能

### 5.1 本地电机控制

- 基于 ADC 反馈角度闭环控制
- 使用轻量梯形速度轨迹生成位置环虚拟目标，限制最大速度和最大加速度
- 使用速度前馈 + PD 算法计算输出，并通过 MCPWM 驱动电机
- 支持目标角度控制
- 支持速度上限控制

### 5.2 保护机制

- 目标到位检测
- 堵转检测
- 最大运动时间超时保护
- 角度命令范围保护
- 相邻电机角度差保护
- 时间戳过期保护

### 5.3 通信能力

- UART 接收上位机指令
- CAN 广播/点对点下发协同控制
- 周期回传本机状态
- 接收其他节点回传状态

### 5.4 参数持久化

当前支持保存以下运行参数：

- `max_diff`
- `async_delay`
- `min_pwm`
- `timeout_s`
- `report_s`

掉电不丢失。

### 5.5 MCPWM 版本同步逻辑

当前模块化代码已从原 `DC_ESP32_ID1.c` 的 LEDC 方案，切换为 `DC_ESP32_ID1_MCPWM.c` 的 MCPWM 方案。主要同步内容如下：

- `hal_motor_esp32.c` 不再使用 `driver/ledc.h`，改为使用 `driver/mcpwm_prelude.h`
- MCPWM 定时器配置为：
  - `resolution_hz = 10000000`
  - `period_ticks = 2000`
  - PWM 频率约为 5 kHz
- 电机正转时：
  - A 路输出 PWM
  - B 路强制低电平
- 电机反转时：
  - B 路输出 PWM
  - A 路强制低电平
- 电机停止时：
  - A / B 两路均强制低电平
- CAN 速率同步为 `TWAI_TIMING_CONFIG_50KBITS()`
- 角度指令范围同步为 `180° ~ 270°`
- 新增轻量运动参数：
  - `TRAJ_MAX_VEL_DPS = 120 °/s`：梯形轨迹最大速度
  - `TRAJ_MAX_ACCEL_DPS2 = 360 °/s²`：梯形轨迹最大加速度
  - `TRAJ_VEL_FF_GAIN = 8 PWM/(°/s)`：速度前馈增益
- 新增动态参数：
  - `timeout_s`：运动超时保护时间，单位秒
  - `report_s`：周期状态上报间隔，单位秒
- 启动时会延迟 `MY_MOTOR_ID * 10 ms`，用于错开多节点同时启动造成的总线冲突
- 初始化完成后延迟 500 ms，再广播当前配置到 CAN 总线
- 每次收到 `CFG` 配置指令并保存后，也会立即向 CAN 总线广播新配置

## 6. 指令格式

### 6.1 正常运动指令

格式：

```text
timestamp,a1,a2,a3,a4,a5,a6[,limit]
```

说明：

- `timestamp`：时间戳，用于防止乱序或过期命令
- `a1 ~ a6`：6 个电机目标角度
- `-1.0` 表示该电机本次忽略
- `limit`：可选，动态覆盖相邻电机角度差限制

示例：

```text
1710000000000,220,230,240,-1,250,260,25
```

含义：

- 1 号电机目标 220°
- 2 号电机目标 230°
- 3 号电机目标 240°
- 4 号电机跳过
- 5 号电机目标 250°
- 6 号电机目标 260°
- 相邻角度差限制为 25°

---

### 6.2 急停指令

```json
{"action":"estop"}
```

效果：

- 本地电机立即停止
- 向 CAN 广播急停命令

---

### 6.3 查询指令

```json
{"action":"query"}
```

效果：

- 本地打印当前位置
- 向 CAN 广播查询帧，要求其他节点上报位置

---

### 6.4 配置指令

格式：

```text
CFG,max_diff,async_delay,min_pwm,timeout_s,report_s
```

示例：

```text
CFG,20,50,4500,6,1
```

含义：

- `max_diff = 20`
- `async_delay = 50 ms`
- `min_pwm = 4500`
- `timeout_s = 6 s`
- `report_s = 1 s`

并会保存到 NVS，同时通过 CAN 广播同步给其他节点。

配置指令兼容较短格式：

```text
CFG,max_diff,async_delay
CFG,max_diff,async_delay,min_pwm
```

如果没有传入 `timeout_s` 或 `report_s`，则继续使用当前已保存的配置值。

## 7. 串口输出格式

程序会通过 `printf` 输出 JSON 文本，便于上位机解析。

例如：

```json
{"motor":"DC", "id":1, "status":"running", "pos":123.45}
```

可能的状态包括：

- `standby`
- `running`
- `arrived`
- `stalled`
- `queried`
- `config_updated`
- `estop_triggered`
- `error`

## 8. 如何移植到其它芯片

建议按以下顺序移植：

### 第一步：保留应用层不动
尽量不要改：

- `main/app/gateway.c`
- `main/app/motor_ctrl.c`
- `main/app/config_mgr.c`
- `main/app/indicator.c`

### 第二步：修改板级配置
修改：

- `main/config/board_config.h`

适配新的：

- MCPWM/PWM 引脚和定时器参数
- ADC 通道
- UART 口
- CAN 引脚
- LED 引脚

### 第三步：重写 HAL 实现文件
例如迁移到 STM32 时：

- `hal_motor_stm32.c`
- `hal_sensor_stm32.c`
- `hal_can_stm32.c`
- `hal_uart_stm32.c`
- `hal_led_stm32.c`
- `hal_storage_stm32.c`
- `hal_system_stm32.c`

只要这些实现的函数签名与现有 `.h` 保持一致，上层代码通常不需要改。

## 9. 如何扩展 BLE / OTA

### 9.1 扩展蓝牙通信
建议新增：

```text
main/hal/hal_ble.h
main/hal/hal_ble_esp32.c
main/app/ble_service.h
main/app/ble_service.c
```

建议职责：

- `hal_ble`：负责底层蓝牙广播、连接、收发
- `ble_service`：负责业务协议映射，例如把 BLE 指令转成 `gateway_process_line()` 可处理的内容

### 9.2 扩展 OTA
建议新增：

```text
main/hal/hal_ota.h
main/hal/hal_ota_esp32.c
main/app/ota_manager.h
main/app/ota_manager.c
```

建议职责：

- `hal_ota`：封装平台 OTA SDK
- `ota_manager`：管理升级流程、版本校验、升级状态回报

## 10. 后续建议优化项

当前已经完成结构解耦，但如果后面继续演进，建议按以下方向优化：

### 10.1 协议进一步抽象
可以把 `gateway.c` 中的协议编解码继续拆出：

- `protocol_uart.c`
- `protocol_can.c`
- `protocol_report.c`

这样会让网关逻辑更清晰。

### 10.2 控制器策略抽象
未来如果不止 PD，还需要 PID、前馈、轨迹规划，可以把 `motor_ctrl` 再拆成：

- `controller_pd.c`
- `controller_pid.c`
- `trajectory_planner.c`

### 10.3 多板型支持
如果未来同一套逻辑需要支持多个硬件版本，可进一步拆出：

```text
config/boards/
  esp32_board_a.h
  esp32_board_b.h
  stm32_board_a.h
```

然后通过编译选项切换板型。

### 10.4 更强的任务解耦
当前任务结构仍然比较轻量。如果后面功能变多，建议拆成独立任务：

- UART 接收任务
- CAN 接收任务
- 控制循环任务
- 状态上报任务
- OTA 任务
- BLE 任务

## 11. 构建说明

本工程基于 ESP-IDF。

常规构建流程示例：

```bash
idf.py build
idf.py flash
idf.py monitor
```

如果已经配置好目标芯片，也可直接：

```bash
idf.py set-target esp32
idf.py build
```

## 12. 注意事项

- 当前 `main/DC_ESP32_ID1.c` 仍然保留，作为原始 LEDC 版本参考
- 当前 `main/DC_ESP32_ID1_MCPWM.c` 仍然保留，作为 MCPWM 单文件版本参考
- 当前真正参与构建的是新的模块化结构与 `main/main.c`
- 若确认新架构稳定，可后续删除旧版单文件实现
- 修改 `board_config.h` 和 `app_config.h` 时，建议同步记录变更原因

## 13. 总结

这次重构的核心价值是：

- 从“单文件堆逻辑”变成“分层模块化工程”
- 从“绑定 ESP32 单文件实现”变成“可迁移的接口架构”
- 从“LEDC 电机输出方案”升级为“当前 MCPWM 电机输出方案”
- 从“难扩展”变成“能自然接入 BLE、OTA、更多节点能力”

如果后续你愿意，我下一步可以继续帮你做两件事之一：

1. 继续把 `gateway.c` 里的 UART/CAN 协议再拆一层
2. 直接把蓝牙和 OTA 的扩展接口骨架也预留出来
