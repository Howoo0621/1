# Master Code Modification Notes

## Purpose
Enable the master to recognize and handle the sensor-error status (status code 4) reported by a slave.

## Files to Modify
`ble_master_esp32/main/app/gateway.c`

## Specific Modifications

### 1. Add a sensor-error tracking array (around line 35)

After the `motor_status` array declaration, add:

```c
/** @brief Per-motor sensor error flag; true means that motor's sensor is faulty */
static bool motor_sensor_error[MOTOR_TOTAL_COUNT];
```

### 2. Initialize the sensor-error flags (in `gateway_init()`)

Inside the `for` loop, add:

```c
motor_sensor_error[i] = false;
```

### 3. Modify the status parsing in `gateway_can_rx_handler()`

Find this code:

```c
const char *status_str = "running";
if (rx_status == 2)      status_str = "arrived";
else if (rx_status == 0) status_str = "standby";
else if (rx_status == 3) status_str = "stalled";
```

Change it to:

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

### 4. Add sensor-error status update logic

After the code that updates `motor_status`, add:

```c
// Update sensor error flag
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

## Workflow

1. The slave's MT6701 fails to read 3 times in a row → it reports status code 4 to the master
2. The master receives status code 4 → recognizes it as `sensor_error`
3. The master reports it to the host over UART/BLE → JSON format containing the error information
4. The slave's sensor recovers → it reports a normal status
5. The master detects recovery → reports a `sensor_recovered` message

## Test Suggestions

1. Disconnect the slave's MT6701 I2C connection and observe whether the master reports a sensor error
2. Reconnect I2C and observe whether the master reports sensor recovery
3. Check whether the host correctly receives the error and recovery messages
