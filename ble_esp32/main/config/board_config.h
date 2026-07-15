#pragma once

/*
 * Board-level hardware configuration.
 * When porting to a different board or chip, change the pin and peripheral
 * parameters in this file first.
 *
 * Target board: ESP32-C3-MINI-1-H4 (RISC-V, 4 MB flash, native USB).
 * Note: on the C3-MINI-1 module GPIO11-17 are bonded to the internal SPI
 * flash and must NOT be used for I/O.
 */

/** @brief JSON report ID for the host link (0 = the gateway itself, 1-6 = CAN slaves). */
#define GATEWAY_JSON_ID     0

/** @brief ESP-IDF UART port used to receive serial commands from the host. */
#define UART_PORT_NUM       0

/* ------------------------------------------------------------------ *
 * CAN / TWAI bus (SIT65HVD230 transceiver).
 * ------------------------------------------------------------------ */

/** @brief CAN/TWAI bus TX GPIO (SIT65HVD230 TX, board IO7). */
#define CAN_TX_PIN          7

/** @brief CAN/TWAI bus RX GPIO (SIT65HVD230 RX, board IO6). */
#define CAN_RX_PIN          6

/** @brief CAN/TWAI receive queue length (number of frames that can be buffered). */
#define CAN_RX_QUEUE_LEN    50

/** @brief CAN/TWAI transmit queue length (number of pending frames that can be buffered). */
#define CAN_TX_QUEUE_LEN    20

/* ------------------------------------------------------------------ *
 * Onboard status LED (single addressable WS2816C pixel).
 * ------------------------------------------------------------------ */

/**
 * @brief Onboard status-indicator LED (WS2816C) data GPIO (board IO0).
 *
 * Driven through the SPI backend so that both RMT TX channels are left free
 * for the external LED strips (see hal_led_esp32.c).
 */
#define LED_PIN             0

/** @brief SPI host used by the onboard status-LED SPI backend (SPI2 is the only general-purpose host on the C3). */
#define LED_SPI_HOST        SPI2_HOST

/* ------------------------------------------------------------------ *
 * Push buttons (active low, pulled up).
 * ------------------------------------------------------------------ */

/** @brief Button 1 input GPIO (BUT1, active low, board IO3). */
#define BUTTON1_PIN         3

/** @brief Button 2 input GPIO (BUT2, active low, board IO10). */
#define BUTTON2_PIN         10

/**
 * @brief BOOT button input GPIO (active low, board IO9).
 *
 * This is the ESP32-C3 strapping/BOOT pin: it must be high at reset for a
 * normal boot, but is free for application use afterwards. It is read as an
 * ordinary pulled-up input and long-pressed to start a bus-wide motor
 * calibration (see buttons.c / main.c).
 */
#define BUTTON_BOOT_PIN     9

/* ------------------------------------------------------------------ *
 * External WS2812 LED strips (one independent state machine each, RMT TX).
 * ------------------------------------------------------------------ */

/** @brief External strip 1 data GPIO (RMT1/D1, board IO4, RMT TX). */
#define STRIP1_PIN          4

/** @brief External strip 2 data GPIO (RMT2/D2, board IO5, RMT TX). */
#define STRIP2_PIN          5

/** @brief Number of WS2812 pixels on external strip 1 (Button 1). */
#define STRIP1_LED_COUNT    9

/** @brief Number of WS2812 pixels on external strip 2 (Button 2). */
#define STRIP2_LED_COUNT    11
