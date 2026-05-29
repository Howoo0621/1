# PWM 控制与角度标定说明

本文档说明 DC 电机系统中 **位置闭环 PWM 控制逻辑** 与 **角度自标定映射关系**，基于当前代码（主控 `DC_motor_master` 与从机 `DC_motor_slave`）。主控 1 号节点与从机 2~6 号节点在位置控制算法上保持一致。

**主要源码：**

| 模块 | 路径 |
|------|------|
| 主控位置控制 | `DC_motor_master/main/app/motor_ctrl.c` |
| 从机位置控制 | `DC_motor_slave/main/app/motor_controller.c` |
| 主控 PWM 驱动 | `DC_motor_master/main/hal/hal_motor_esp32.c` |
| 主控角度标定 | `DC_motor_master/main/app/angle_calibration.c` |
| 主控角度映射 | `DC_motor_master/main/hal/hal_sensor_esp32.c` |
| 从机角度映射 | `DC_motor_slave/main/hal/esp32/hal_encoder_esp32.c` |
| 应用参数 | `DC_motor_master/main/config/app_config.h`、`DC_motor_slave/main/app/app_config.h` |

---

## 1. 控制架构概览

主循环周期为 **10 ms**（`CONTROL_LOOP_MS`），每周期调用 `motor_ctrl_update()`（主控）或 `motor_ctrl_update()`（从机）计算一次 PWM 输出。

```mermaid
flowchart TD
    A[目标角度 target_angle] --> B[梯形轨迹 ideal_angle / profile_velocity]
    B --> C["PD + 速度前馈<br/>output = Kp·error + Kd·derivative + FF·profile_velocity"]
    C --> D{启动阶段?}
    D -->|是| E[斜坡 PWM 覆盖 PD 输出]
    D -->|否| F[死区补偿 min_pwm + 外圈爬行 creep]
    E --> G["限幅 ±max_speed / set_speed"]
    F --> G
    G --> H["hal_motor_set_speed / hal_pwm_set_speed<br/>→ MCPWM 占空比"]
    I[传感器 now_angle] --> C
    I --> J[到位 / 堵转 / 超时判定]
```

**核心控制量：**

- `target_angle`：本次运动最终目标（度）
- `ideal_angle`：梯形轨迹规划器输出的“当前应到达角度”
- `now_angle`：经标定映射后的机械角度（`hal_sensor_read_angle` / `hal_encoder_read_angle`）
- `error = ideal_angle - now_angle`：跟踪轨迹误差（非直接盯最终目标）

---

## 2. PWM 控制逻辑（位置模式）

### 2.1 PD + 速度前馈

正常运行阶段（非启动阶段）每周期计算：

```
output = Kp × error + Kd × derivative + TRAJ_VEL_FF_GAIN × profile_velocity
```

其中：

- `error = ideal_angle - now_angle`
- `derivative = error - previous_error`（每 10 ms 一次，等价于误差变化率）
- `profile_velocity`：梯形轨迹当前速度（度/秒）

**默认参数（主控 `app_config.h`）：**

| 参数 | 宏名 | 默认值 | 含义 |
|------|------|--------|------|
| 比例系数 | `MOTOR_KP` | 500 | 误差越大，PWM 越大 |
| 微分系数 | `MOTOR_KD` | 50 | 抑制过快、减小超调 |
| 速度前馈 | `TRAJ_VEL_FF_GAIN` | 8 | 度/秒 → PWM 抽象值 |
| 最大 PWM | `MOTOR_MAX_PWM` | 10000 | 软件速度上限 |
| 默认运动限速 | `MOTOR_DEFAULT_MAX_SPEED` | 8000 | 单次命令 `max_speed` 默认 |
| 最小有效 PWM | `DEFAULT_MIN_PWM` | 3500 | 死区补偿（可经 NVS/CAN 配置） |

输出最终限幅在 `±current_set_speed`（或从机 `±set_speed`）内，且不超过 `±MOTOR_MAX_PWM`。

### 2.2 梯形轨迹规划

`update_profile()` 每 10 ms 更新 `ideal_angle` 与 `profile_velocity`：

| 参数 | 宏名 | 默认值 |
|------|------|--------|
| 最大速度 | `TRAJ_MAX_VEL_DPS` | 120 °/s |
| 最大加速度 | `TRAJ_MAX_ACCEL_DPS2` | 360 °/s² |

**行为简述：**

1. 根据剩余距离 `target_angle - ideal_angle` 判断方向。
2. 若剩余距离大于减速距离 \(v^2 / (2a)\)，则加速；否则减速。
3. 速度钳在 `[0, TRAJ_MAX_VEL_DPS]`，并更新 `ideal_angle += profile_velocity × dt`。
4. 接近目标且速度很小时，将 `ideal_angle` 锁定为 `target_angle`。

电机“应该去哪”由 `ideal_angle` 决定；PD 负责把实际角度拉到轨迹上。

### 2.3 运行阶段与 PWM 变化

| 阶段 | 触发条件 | 电机 / PWM 行为 |
|------|----------|-----------------|
| **待机** | `motor_ctrl_stop()` 或未发目标 | PWM = 0，`STANDBY` |
| **收到新目标** | `motor_ctrl_set_target()` | 进入 `RUNNING`，`is_startup_phase = 1`，轨迹从当前角复位 |
| **启动阶段** | 默认最长 300 ms，或单周期角度变化 > 0.5° | **不用 PD 结果**；PWM 从 2500 起每 10 ms +200，方向与目标一致，且不超过 PD 估算值与 `max_speed` |
| **正常运动** | 退出启动阶段后 | PD + 前馈随轨迹变化；受 `±max_speed` 限幅 |
| **死区补偿** | 非启动且 \|output\| < min_pwm | 抬到 ±min_pwm，克服静摩擦 |
| **外圈爬行** | 误差在 (0.3°, 1.5°] | 强制至少 ±min_pwm 向目标方向，避免在容差边缘提前停 |
| **到位** | \|目标−当前\| ≤ 0.3° 且变化率/轨迹速度很小 | PWM → 0，状态 `ARRIVED` |
| **堵转保护** | 误差 > 1.5° 且角度几乎不动，连续计数超阈值 | PWM → 0，状态 `STALLED` |
| **超时** | 运动时间 > 配置超时（默认 6 s） | PWM → 0，`STALLED` |
| **传感器失败** | 读角无效 | 立即停转，保护 |

**启动阶段 PWM 公式：**

```
startup_pwm = STARTUP_INITIAL_PWM + (startup_counter / CONTROL_LOOP_MS) × STARTUP_PWM_STEP
```

| 启动相关参数 | 值 |
|--------------|-----|
| `STARTUP_INITIAL_PWM` | 2500 |
| `STARTUP_PWM_STEP` | 200 / 周期 |
| `STARTUP_PHASE_MS` | 300 ms |
| `STARTUP_SUCCESS_THRESHOLD` | 0.5° / 周期 |

**到位与容差：**

| 概念 | 宏名 | 值 |
|------|------|-----|
| 内圈死区（轨迹/停机） | `MOTOR_ARRIVE_DEADBAND` | 0.3° |
| 外圈容差（爬行区上界） | `MOTOR_ALLOW_ERROR` | 1.5° |
| 到位微分阈值 | `ARRIVE_DERIV_THRESHOLD` | 0.1 |

### 2.4 抽象 PWM → 硬件 H 桥

软件使用 **-10000 ~ +10000** 的抽象速度值；HAL 转换为 MCPWM 比较值：

```
compare_val = |speed| × MOTOR_MCPWM_PERIOD_TICKS / MOTOR_MAX_PWM
```

| 硬件参数 | 值 |
|----------|-----|
| `MOTOR_MCPWM_RESOLUTION_HZ` | 10 MHz |
| `MOTOR_MCPWM_PERIOD_TICKS` | 2000 → PWM 频率约 5 kHz |
| 满速 compare | 2000（100% 占空比一侧） |

**方向：**

- `speed > 0`：A 脚 PWM，B 脚强制低（正转）
- `speed < 0`：B 脚 PWM，A 脚强制低（反转）
- `speed = 0`：A、B 均强制低（制动/空闲）

**结论：** PWM 数值越大，单侧桥臂占空比越高、转矩越大；符号决定正反转。

### 2.5 从机差异说明

从机 `motor_controller.c` 算法与主控一致，子模式略有扩展：

- `SUB_MODE_POSITION`：位置闭环（与主控相同）
- `SUB_MODE_SPEED`：开环定速，直接 `set_speed`
- `SUB_MODE_TIMED`：定时模式，内部仍按位置逻辑但限速为满速

常量命名对应关系示例：主控 `MOTOR_ARRIVE_DEADBAND` ↔ 从机 `POSITION_ARRIVE_DEADBAND`（均为 0.3°）。

---

## 3. 角度标定与映射

### 3.1 传感器原始读数

MT6701 经 I2C 读取 14 位角度计数：

```
raw_angle = (raw_count / 16384) × 360°    // 范围约 0 ~ 360°
```

- **标定过程**中使用 `hal_sensor_read_raw_angle` / `hal_encoder_read_raw_angle`（**不经过映射**）。
- **正常运行**中使用 `hal_sensor_read_angle` / `hal_encoder_read_angle`（**经过映射**）。

### 3.2 自标定流程

上电调用 `angle_calibration_load_or_run()`：优先从 NVS 加载；无效则执行 `angle_calibration_run()`。

**步骤：**

1. `clear_angle_map()`，清除映射。
2. **正转**：固定 PWM `+ANGLE_CALIB_PWM`（4800），顶到机械正转极限。
3. 堵转后记录 `raw_at_forward_limit`。
4. **反转**：固定 PWM `-ANGLE_CALIB_PWM`，顶到机械反转极限。
5. 堵转后记录 `raw_at_reverse_limit`。
6. 建立映射并写入 NVS。

**堵转判定（标定专用）：**

| 参数 | 值 |
|------|-----|
| 启动忽略时间 | `ANGLE_CALIB_SETTLE_MS` = 500 ms |
| 角度变化阈值 | `ANGLE_CALIB_STALL_DELTA_DEG` = 0.02° / 周期 |
| 连续周期数 | `ANGLE_CALIB_STALL_CYCLES` = 50（约 500 ms） |
| 单向超时 | `ANGLE_CALIB_TIMEOUT_MS` = 15000 ms |

检测到堵转后：PWM 降至 1/9 → 停转 → 再读一次原始角作为该端极限值。

### 3.3 映射公式

标定完成后调用：

```c
hal_sensor_set_angle_map(
    raw_at_reverse_limit,   // 反转极限原始角 → 映射为 0°
    raw_at_forward_limit,   // 正转极限原始角 → 映射为 75°
    ANGLE_CALIB_REVERSE_LIMIT_DEG,  // 0°
    ANGLE_CALIB_FORWARD_LIMIT_DEG   // 75°
);
```

**线性比例映射：**

```
span = signed_angle_delta(raw_rev, raw_fwd)   // 跨 0°/360° 时归一化到 (-180, 180]
ratio = clamp( signed_angle_delta(raw_rev, raw) / span, 0, 1 )
mapped_angle = 0° + ratio × 75°
```

即：反转极限原始角 → **0°**，正转极限原始角 → **75°**，中间按行程比例线性插值。

**有效性：** 两端原始角跨度须 ≥ `ANGLE_CALIB_MIN_RAW_SPAN`（5°），否则映射失败。

**NVS 存储：** 两端原始角以 ×100 整数存入（`cal_rev_x100`、`cal_fwd_x100`），magic = `0x43414C31`。

### 3.4 标定角 vs 运行角

| 概念 | 角度范围 | 说明 |
|------|----------|------|
| 标定映射范围 | 0° ~ 75° | 全机械行程两端 |
| 正常运行命令范围 | 3.5° ~ 72.5° | `ANGLE_OP_MIN/MAX`，两端机械留白 |
| 反转端留白 | `ANGLE_LIMIT_MARGIN_REV_DEG` = 3.5° | |
| 正转端留白 | `ANGLE_LIMIT_MARGIN_FWD_DEG` = 2.5° | |

`motor_ctrl_set_target()` 会将目标钳在 `ANGLE_OP_MIN_DEG` ~ `ANGLE_OP_MAX_DEG`。

---

## 4. 关键参数速查表

### 4.1 控制与保护

| 类别 | 参数 | 值 |
|------|------|-----|
| 控制周期 | `CONTROL_LOOP_MS` | 10 ms |
| 默认超时 | `DEFAULT_TIMEOUT_S` | 6 s |
| 堵转计数（正常） | `STALL_DETECT_CYCLES` | 200 × 10 ms ≈ 2 s |
| 堵转计数（启动） | `STALL_DETECT_CYCLES_STARTUP` | 300 |
| 堵转微分阈值 | `STALL_DERIV_THRESHOLD` | 0.2 |
| 标定 PWM | `ANGLE_CALIB_PWM` | ±4800 |

### 4.2 角度与映射

| 类别 | 参数 | 值 |
|------|------|-----|
| 映射机械角上限 | `ANGLE_CALIB_MAX_DEG` | 75° |
| 映射机械角下限 | `ANGLE_CALIB_MIN_DEG` | 0° |
| 运行命令下限 | `ANGLE_OP_MIN_DEG` | 3.5° |
| 运行命令上限 | `ANGLE_OP_MAX_DEG` | 72.5° |

---

## 5. 一句话总结

**运行中：** 每 10 ms 用梯形轨迹生成 `ideal_angle`，以 PD + 速度前馈计算 PWM；启动阶段用斜坡 PWM 克服静摩擦；正常阶段施加死区补偿与末段爬行；最后限幅并驱动 H 桥。**标定中：** 用固定 PWM 顶到两机械极限，记录两端 **原始 0~360° 角**，再 **线性映射到 0°~75°** 供闭环与上报使用。

---

## 6. 修订记录

| 日期 | 说明 |
|------|------|
| 2026-05-25 | 初版，依据 `motor_ctrl.c`、`angle_calibration.c`、`hal_sensor_esp32.c` 等当前实现整理 |
