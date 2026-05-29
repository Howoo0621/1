# 主机代码修改说明

## 目的
使主机能够识别并处理从机上报的传感器错误状态（状态码 4）

## 需要修改的文件
`DC_motor_master/main/app/gateway.c`

## 具体修改内容

### 1. 添加传感器错误跟踪数组（在第35行附近）

在 `motor_status` 数组声明后添加：

```c
/** @brief 电机传感器错误标志，true表示该电机传感器有故障 */
static bool motor_sensor_error[MOTOR_TOTAL_COUNT];
```

### 2. 初始化传感器错误标志（在 `gateway_init()` 函数中）

在 `for` 循环内添加：

```c
motor_sensor_error[i] = false;
```

### 3. 修改 `gateway_can_rx_handler()` 函数中的状态解析

找到这段代码：

```c
const char *status_str = "running";
if (rx_status == 2)      status_str = "arrived";
else if (rx_status == 0) status_str = "standby";
else if (rx_status == 3) status_str = "stalled";
```

修改为：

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
```

### 4. 添加传感器错误状态更新逻辑

在更新 `motor_status` 的代码后添加：

```c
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
}
```

## 工作流程

1. 从机MT6701连续读取失败3次 → 上报状态码4到主机
2. 主机接收到状态码4 → 识别为 `sensor_error`
3. 主机通过UART/BLE上报到上位机 → JSON格式包含错误信息
4. 从机传感器恢复 → 上报正常状态
5. 主机识别恢复 → 上报 `sensor_recovered` 消息

## 测试建议

1. 断开从机MT6701的I2C连接，观察主机是否上报传感器错误
2. 重新连接I2C，观察主机是否上报传感器恢复
3. 检查上位机是否正确接收到错误和恢复消息
