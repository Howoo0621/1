# 电机启动困难和堵转问题修复说明

## 问题分析

电机在启动时容易转不动，导致堵转保护触发。经过代码分析，发现以下问题：

### 1. **死区补偿值过高**
- 原值：`DEFAULT_MIN_PWM = 4500` (45%占空比)
- 问题：启动时PWM跳变过大，可能导致电机扭矩不稳定或启动困难

### 2. **堵转检测过于敏感**
- 原值：`STALL_DETECT_CYCLES = 150` (1.5秒)
- 原值：`STALL_SPEED_THRESH = 0.3度/周期`
- 问题：电机从静止启动需要时间克服静摩擦，在启动阶段容易被误判为堵转

### 3. **缺少启动加速过程**
- 问题：电机从0直接跳到PD控制器计算的PWM值，没有渐进启动过程
- 影响：静止启动时惯性大，突然施加大PWM可能导致启动失败

### 4. **缺少启动诊断信息**
- 问题：无法判断电机是否真的在运动，还是卡死不动
- 影响：难以定位问题根源

## 修改方案

### 1. 优化死区补偿参数 (app_config.h)

```c
// 降低死区补偿值，使启动更平滑
#define DEFAULT_MIN_PWM      3500  // 从4500降低到3500

// 新增启动阶段参数
#define STARTUP_INITIAL_PWM  2500  // 启动初始PWM (25%)
#define STARTUP_PHASE_MS     300   // 启动阶段持续300ms
#define STARTUP_PWM_STEP     200   // 每10ms增加200 PWM
```

### 2. 放宽启动阶段的堵转检测 (app_config.h)

```c
// 正常运行时的堵转检测
#define STALL_DETECT_CYCLES  200   // 从150增加到200 (2秒)
#define STALL_SPEED_THRESH   0.2f  // 从0.3降低到0.2

// 启动阶段的堵转检测（更宽松）
#define STALL_DETECT_CYCLES_STARTUP  300   // 3秒
#define STALL_SPEED_THRESH_STARTUP   0.1f  // 0.1度/周期
```

### 3. 添加启动阶段管理 (motor_controller.h/c)

在 `motor_ctrl_t` 结构体中新增字段：
```c
uint16_t startup_counter;    // 启动阶段计数器
bool     is_startup_phase;   // 是否处于启动阶段
float    last_angle;         // 上一周期角度（检测实际运动）
```

### 4. 实现渐进式启动算法 (motor_controller.c)

**启动逻辑：**
1. 收到新目标时，进入启动阶段
2. PWM从 `STARTUP_INITIAL_PWM` (2500) 开始
3. 每10ms增加 `STARTUP_PWM_STEP` (200)
4. 检测到角度变化 > 0.5度时，认为启动成功，退出启动阶段
5. 启动阶段超时（300ms）后自动退出，进入正常PD控制

**关键代码片段：**
```c
/* 启动阶段：渐进式加速 */
if (ctrl->is_startup_phase) {
    int startup_pwm = STARTUP_INITIAL_PWM + 
                     (ctrl->startup_counter / CONTROL_LOOP_MS) * STARTUP_PWM_STEP;
    
    // 限制不超过PD计算值和最大速度
    int max_startup = (int)fabsf(output);
    if (max_startup > ctrl->set_speed) max_startup = ctrl->set_speed;
    if (startup_pwm > max_startup) startup_pwm = max_startup;
    
    // 保持方向
    if (output < 0) startup_pwm = -startup_pwm;
    output = (float)startup_pwm;
}
```

### 5. 添加诊断日志

新增以下日志输出：
- 收到新目标时：打印目标角度、当前角度、速度
- 启动阶段：每100ms打印PWM、角度、角度变化量
- 启动成功：打印角度变化量
- 堵转时：打印当前角度、目标角度、PWM值、堵转计数
- 超时时：打印当前角度、目标角度

## 修改效果

### 启动过程示例：
```
[MOTOR_CTRL] New target: mode=1, target=180.0°, current=45.0°, speed=8000
[MOTOR_CTRL] Startup: pwm=2500, angle=45.0°, target=180.0°, Δangle=0.00°
[MOTOR_CTRL] Startup: pwm=4500, angle=45.2°, target=180.0°, Δangle=0.20°
[MOTOR_CTRL] Startup: pwm=6500, angle=46.8°, target=180.0°, Δangle=1.60°
[MOTOR_CTRL] Startup successful, motor moving (Δangle=1.60°)
```

### 优势：
1. **更平滑的启动**：PWM从2500逐步增加，减少启动冲击
2. **更智能的检测**：检测到实际运动后立即退出启动阶段
3. **更宽松的保护**：启动阶段堵转检测时间延长到3秒
4. **更好的诊断**：详细的日志帮助定位问题

## 参数调优建议

如果启动仍有问题，可以调整以下参数：

### 如果启动太慢：
```c
#define STARTUP_INITIAL_PWM  3000  // 增加初始PWM
#define STARTUP_PWM_STEP     300   // 增加步进值
```

### 如果启动太猛：
```c
#define STARTUP_INITIAL_PWM  2000  // 降低初始PWM
#define STARTUP_PWM_STEP     100   // 降低步进值
#define STARTUP_PHASE_MS     500   // 延长启动时间
```

### 如果仍然误报堵转：
```c
#define STALL_DETECT_CYCLES_STARTUP  500  // 进一步延长检测时间
#define STALL_SPEED_THRESH_STARTUP   0.05f // 进一步降低速度阈值
```

### 如果死区补偿不够：
```c
#define DEFAULT_MIN_PWM      4000  // 增加死区补偿值
```

## 测试建议

1. **观察启动日志**：查看PWM增长过程和角度变化
2. **测试不同负载**：空载、轻载、重载下的启动表现
3. **测试不同角度**：从不同起始位置启动
4. **长时间运行**：确认不会误报堵转

## 文件修改清单

- `main/app/app_config.h` - 参数配置
- `main/app/motor_controller.h` - 结构体定义
- `main/app/motor_controller.c` - 控制算法实现

## 编译方法

```bash
# 设置ESP-IDF环境
. $HOME/esp/esp-idf/export.sh  # Linux/Mac
# 或
%userprofile%\esp\esp-idf\export.bat  # Windows

# 编译（指定电机ID）
cd c:\my\远程仓库\code_slave
idf.py build -DMOTOR_ID=2

# 烧录
idf.py -p COM3 flash monitor
```
