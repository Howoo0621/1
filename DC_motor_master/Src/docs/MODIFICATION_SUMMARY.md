/**
 * 主机和从机代码修改完成总结
 * ​
 * 目标：将ADC角度传感器替换为MT6701磁编码器（I2C接口）
 * 配置：SDA=IO17, SCL=IO18, 频率=100kHz, 连续失败3次上报错误
 */

## 从机代码修改（DC_motor_slave）- 已完成 ✅

### 1. 新增文件
- `main/hal/hal_encoder.h` - MT6701编码器HAL接口
- `main/hal/esp32/hal_encoder_esp32.c` - MT6701 I2C驱动实现

### 2. 修改的文件
- `main/app/app_config.h` - 添加I2C和MT6701配置参数
- `main/app/motor_controller.h` - 添加 MOTOR_STATUS_SENSOR_ERROR = 4
- `main/app/motor_controller.c` - 使用hal_encoder接口替代hal_adc
- `main/app/app_main.c` - 初始化编码器，检测连续3次失败后上报
- `main/CMakeLists.txt` - 使用hal_encoder_esp32.c替代hal_adc_esp32.c

### 3. 关键配置
```c
#define MT6701_I2C_PORT      I2C_NUM_0
#define MT6701_SDA_PIN       17
#define MT6701_SCL_PIN       18
#define MT6701_I2C_ADDR      0x06
#define MT6701_ANGLE_REG     0x03
#define MT6701_I2C_FREQ_HZ   100000
#define MT6701_I2C_TIMEOUT_MS  50
#define SENSOR_ERROR_THRESHOLD  3
#define SENSOR_ANGLE_MAX     360.0f
```

## 主机代码修改（DC_motor_master）- 已完成 ✅

### 1. 修改的文件
- `main/config/board_config.h` - 添加MT6701 I2C配置
- `main/config/app_config.h` - 更新传感器参数为360度全量程
- `main/hal/hal_sensor.h` - 更新接口支持编码器
- `main/hal/hal_sensor_esp32.c` - 完全重写为MT6701 I2C驱动

### 2. 需要手动完成的修改
**文件：`main/app/gateway.c`**

由于文件编码问题，需要手动添加以下3处修改：

#### 修改1：添加传感器错误跟踪变量（约第35行）
在 `static uint8_t motor_status[MOTOR_TOTAL_COUNT];` 后添加：

```c
/** @brief 电机传感器错误标志，true表示该电机传感器有故障 */
static bool motor_sensor_error[MOTOR_TOTAL_COUNT];

/** @brief 本机传感器错误已上报标志，避免重复上报 */
static bool local_sensor_error_reported = false;
```

#### 修改2：初始化传感器错误标志（在gateway_init()函数中，约第85行）
在for循环内添加：

```c
motor_sensor_error[i] = false;
```

在for循环后添加：

```c
local_sensor_error_reported = false;
```

#### 修改3：在gateway_can_rx_handler()函数中识别传感器错误（约第200行）
找到这段代码：

```c
const char *status_str = "running";
if (rx_status == 2)      status_str = "arrived";
else if (rx_status == 0) status_str = "standby";
else if (rx_status == 3) status_str = "stalled";

ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"pos\":%.2f}\n",
                (unsigned long)id, status_str, current_pos);

// 更新电机状态跟踪
if (id >= 1 && id <= MOTOR_TOTAL_COUNT) {
    motor_status[id - 1] = rx_status;
}
```

替换为：

```c
const char *status_str = "running";
bool is_sensor_error = false;

if (rx_status == 2)      status_str = "arrived";
else if (rx_status == 0) status_str = "standby";
else if (rx_status == 3) status_str = "stalled";
else if (rx_status == 4) {
    status_str = "sensor_error";
    is_sensor_error = true;
}

// 更新电机状态跟踪
if (id >= 1 && id <= MOTOR_TOTAL_COUNT) {
    motor_status[id - 1] = rx_status;
    
    // 更新传感器错误标志
    if (is_sensor_error && !motor_sensor_error[id - 1]) {
        motor_sensor_error[id - 1] = true;
        ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"sensor_error\", "
                        "\"msg\":\"Motor %lu encoder read failed\", \"pos\":%.2f}\n",
                        (unsigned long)id, (unsigned long)id, current_pos);
    } else if (!is_sensor_error && motor_sensor_error[id - 1]) {
        motor_sensor_error[id - 1] = false;
        ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"sensor_recovered\", "
                        "\"msg\":\"Motor %lu encoder recovered\", \"pos\":%.2f}\n",
                        (unsigned long)id, (unsigned long)id, current_pos);
    } else if (!is_sensor_error) {
        ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"pos\":%.2f}\n",
                        (unsigned long)id, status_str, current_pos);
    }
} else {
    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"pos\":%.2f}\n",
                    (unsigned long)id, status_str, current_pos);
}
```

## 工作流程

1. **从机检测** → MT6701连续读取失败3次
2. **从机上报** → 通过CAN发送状态码4到主机
3. **主机识别** → 解析状态码4为sensor_error
4. **主机上报** → 通过UART/BLE发送JSON到上位机
5. **传感器恢复** → 从机检测到读取成功
6. **恢复通知** → 主机上报sensor_recovered消息

## JSON消息格式

```json
// 传感器错误
{"motor":"DC", "id":2, "status":"sensor_error", "msg":"Motor 2 encoder read failed", "pos":123.45}

// 传感器恢复
{"motor":"DC", "id":2, "status":"sensor_recovered", "msg":"Motor 2 encoder recovered", "pos":123.45}
```

## 编译说明

### 从机编译
```bash
cd DC_motor_slave
idf.py build -DMOTOR_ID=2
```

### 主机编译
```bash
cd DC_motor_master
idf.py build
```

## 注意事项

1. **I2C引脚配置**：确保IO17和IO18没有被其他外设占用
2. **上拉电阻**：MT6701的I2C线路需要上拉电阻（通常2.2K-4.7K）
3. **电源**：MT6701需要3.3V供电
4. **连接**：确保SDA、SCL、GND、VCC正确连接
5. **测试**：可以使用i2cdetect工具验证MT6701是否正确连接（地址0x06）

## 测试步骤

1. 断开MT6701的I2C连接，观察主机是否上报传感器错误
2. 重新连接I2C，观察主机是否上报传感器恢复
3. 检查上位机是否正确接收到错误和恢复消息
4. 测试电机控制功能是否正常
5. 验证360度全量程角度读取是否准确
