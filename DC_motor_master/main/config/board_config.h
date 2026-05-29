#pragma once

/*
 * 板级硬件配置。
 * 移植到不同开发板或芯片时，优先修改本文件中的引脚和外设参数。
 */

/** @brief 网关上位机 JSON 上报用 ID（0 表示网关自身，1~6 留给 CAN 从机）。 */
#define GATEWAY_JSON_ID     0

/** @brief ESP-IDF UART 外设端口号，用于接收上位机串口命令。 */
#define UART_PORT_NUM       0

/** @brief H 桥电机驱动 A 端 PWM 输出 GPIO。 */
#define MOTOR_PIN_A         16

/** @brief H 桥电机驱动 B 端 PWM 输出 GPIO。 */
#define MOTOR_PIN_B         15   

/** @brief MT6701 磁编码器 I2C 端口号。 */
#define MT6701_I2C_PORT     0

/** @brief MT6701 磁编码器 I2C SDA 引脚 GPIO。 */
#define MT6701_SDA_PIN      17

/** @brief MT6701 磁编码器 I2C SCL 引脚 GPIO。 */
#define MT6701_SCL_PIN      18

/** @brief MT6701 磁编码器 I2C 7位地址。 */
#define MT6701_I2C_ADDR     0x06

/** @brief MT6701 角度寄存器地址。 */
#define MT6701_ANGLE_REG    0x03

/** @brief MT6701 I2C 时钟频率，单位 Hz。 */
#define MT6701_I2C_FREQ_HZ  400000

/** @brief MT6701 I2C 读取超时时间，单位毫秒。 */
#define MT6701_I2C_TIMEOUT_MS  50

/** @brief 传感器连续读取失败阈值（超过此值上报错误）。 */
#define SENSOR_ERROR_THRESHOLD  3

/** @brief CAN/TWAI 总线发送引脚 GPIO。 */
#define CAN_TX_PIN          5

/** @brief CAN/TWAI 总线接收引脚 GPIO。 */
#define CAN_RX_PIN          4

/** @brief 板载可寻址 RGB LED 的数据引脚 GPIO（ESP32-C3 常用开发板为 GPIO8）。 */
#define LED_PIN             8

/** @brief CAN/TWAI 接收队列长度，表示可缓存的接收帧数量。 */
#define CAN_RX_QUEUE_LEN    50

/** @brief CAN/TWAI 发送队列长度，表示可缓存的待发送帧数量。 */
#define CAN_TX_QUEUE_LEN    20

/** @brief MCPWM 定时器分辨率，单位 Hz；10 MHz 表示每个计数 tick 为 0.1 us。 */
#define MOTOR_MCPWM_RESOLUTION_HZ 10000000

/** @brief MCPWM 周期计数值；10 MHz / 2000 = 5 kHz PWM 频率。 */
#define MOTOR_MCPWM_PERIOD_TICKS  2000
