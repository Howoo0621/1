/**
 * Summary of completed master and slave code modifications
 *
 * Goal: replace the ADC angle sensor with an MT6701 magnetic encoder (I2C interface)
 * Config: SDA=IO17, SCL=IO18, frequency=100kHz, report an error after 3 consecutive failures
 */

## Slave Code Modifications (DC_motor_slave) - Completed ✅

### 1. New Files
- `main/hal/hal_encoder.h` - MT6701 encoder HAL interface
- `main/hal/esp32/hal_encoder_esp32.c` - MT6701 I2C driver implementation

### 2. Modified Files
- `main/app/app_config.h` - added I2C and MT6701 configuration parameters
- `main/app/motor_controller.h` - added MOTOR_STATUS_SENSOR_ERROR = 4
- `main/app/motor_controller.c` - use the hal_encoder interface instead of hal_adc
- `main/app/app_main.c` - initialize the encoder, report after detecting 3 consecutive failures
- `main/CMakeLists.txt` - use hal_encoder_esp32.c instead of hal_adc_esp32.c

### 3. Key Configuration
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

## Master Code Modifications (ble_master_esp32) - Completed ✅

### 1. Modified Files
- `main/config/board_config.h` - added MT6701 I2C configuration
- `main/config/app_config.h` - updated sensor parameters to full 360-degree range
- `main/hal/hal_sensor.h` - updated the interface to support an encoder
- `main/hal/hal_sensor_esp32.c` - fully rewritten as an MT6701 I2C driver

### 2. Modifications to Be Done Manually
**File: `main/app/gateway.c`**

Due to a file-encoding issue, the following 3 modifications need to be added manually:

#### Modification 1: Add sensor-error tracking variables (around line 35)
After `static uint8_t motor_status[MOTOR_TOTAL_COUNT];`, add:

```c
/** @brief Per-motor sensor error flag; true means that motor's sensor is faulty */
static bool motor_sensor_error[MOTOR_TOTAL_COUNT];

/** @brief Local sensor-error already-reported flag, to avoid duplicate reports */
static bool local_sensor_error_reported = false;
```

#### Modification 2: Initialize the sensor-error flags (in gateway_init(), around line 85)
Inside the for loop, add:

```c
motor_sensor_error[i] = false;
```

After the for loop, add:

```c
local_sensor_error_reported = false;
```

#### Modification 3: Recognize sensor errors in gateway_can_rx_handler() (around line 200)
Find this code:

```c
const char *status_str = "running";
if (rx_status == 2)      status_str = "arrived";
else if (rx_status == 0) status_str = "standby";
else if (rx_status == 3) status_str = "stalled";

ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"pos\":%.2f}\n",
                (unsigned long)id, status_str, current_pos);

// Update motor status tracking
if (id >= 1 && id <= MOTOR_TOTAL_COUNT) {
    motor_status[id - 1] = rx_status;
}
```

Replace it with:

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

// Update motor status tracking
if (id >= 1 && id <= MOTOR_TOTAL_COUNT) {
    motor_status[id - 1] = rx_status;
    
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
    } else if (!is_sensor_error) {
        ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"pos\":%.2f}\n",
                        (unsigned long)id, status_str, current_pos);
    }
} else {
    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"pos\":%.2f}\n",
                    (unsigned long)id, status_str, current_pos);
}
```

## Workflow

1. **Slave detection** → MT6701 fails to read 3 times in a row
2. **Slave report** → sends status code 4 to the master over CAN
3. **Master recognition** → parses status code 4 as sensor_error
4. **Master report** → sends JSON to the host over UART/BLE
5. **Sensor recovery** → the slave detects a successful read
6. **Recovery notification** → the master reports a sensor_recovered message

## JSON Message Format

```json
// Sensor error
{"motor":"DC", "id":2, "status":"sensor_error", "msg":"Motor 2 encoder read failed", "pos":123.45}

// Sensor recovered
{"motor":"DC", "id":2, "status":"sensor_recovered", "msg":"Motor 2 encoder recovered", "pos":123.45}
```

## Build Instructions

### Build the slave
```bash
cd DC_motor_slave
idf.py build -DMOTOR_ID=2
```

### Build the master
```bash
cd ble_master_esp32
idf.py build
```

## Notes

1. **I2C pin configuration**: make sure IO17 and IO18 are not used by other peripherals
2. **Pull-up resistors**: the MT6701 I2C lines need pull-up resistors (typically 2.2K-4.7K)
3. **Power**: the MT6701 requires a 3.3V supply
4. **Wiring**: make sure SDA, SCL, GND, and VCC are connected correctly
5. **Testing**: you can use the i2cdetect tool to verify that the MT6701 is connected correctly (address 0x06)

## Test Steps

1. Disconnect the MT6701 I2C connection and observe whether the master reports a sensor error
2. Reconnect I2C and observe whether the master reports sensor recovery
3. Check whether the host correctly receives the error and recovery messages
4. Test whether the motor control functions work normally
5. Verify that full 360-degree angle readout is accurate
