#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

#include <stdint.h>

#define BOARD_CAN_TX_PIN       GPIO_PIN_12
#define BOARD_CAN_RX_PIN       GPIO_PIN_11
#define BOARD_PWM_EN_PIN       GPIO_PIN_1
#define BOARD_PWM_PH_PIN       GPIO_PIN_0
#define BOARD_DRV_SLEEP_PIN    GPIO_PIN_7
#define BOARD_DRV_FAULT_PIN    GPIO_PIN_6
#define BOARD_LED_PIN          GPIO_PIN_2
#define BOARD_IPROPI_GPIO_PIN   GPIO_PIN_3
#define BOARD_IPROPI_ADC_CHANNEL ADC_CHANNEL_3
#define BOARD_I2C_SCL_PIN      GPIO_PIN_10
#define BOARD_I2C_SDA_PIN      GPIO_PIN_11

#define BOARD_PWM_FREQUENCY_HZ  5000U

/* ---- Angle / hall-effect sensor selection --------------------------------
 * The angle sensor is abstracted behind angle_sensor.h. Select the fitted part
 * HERE; the matching backend driver (sensor_<part>.c) compiles in and the other
 * backends compile to nothing. Switching sensors needs no change to any other
 * source file — only this one line. */
#define ANGLE_SENSOR_MT6701   1
#define ANGLE_SENSOR_KTH5502  2

#ifndef ANGLE_SENSOR
#define ANGLE_SENSOR          ANGLE_SENSOR_KTH5502
#endif

/* Per-sensor 7-bit I2C slave addresses (all sit on I2C2, PB10=SCL / PB11=SDA). */
#define MT6701_I2C_ADDR       0x06U
#define KTH5502_I2C_ADDR      0x6AU
#define BOARD_IPROPI_GAIN_UA    1000U
#define BOARD_IPROPI_R_OHM      2200U
#define BOARD_IPROPI_ADC_MAX    4095U
#define BOARD_IPROPI_VREF_MV    3300U

#endif /* BOARD_CONFIG_H */
