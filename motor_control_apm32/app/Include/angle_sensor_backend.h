#ifndef ANGLE_SENSOR_BACKEND_H
#define ANGLE_SENSOR_BACKEND_H

#include <stdint.h>

/*
 * Backend contract for a concrete angle sensor.
 *
 * Exactly ONE backend is compiled in, chosen by ANGLE_SENSOR in board_config.h.
 * Each backend guards its whole body with:
 *     #if ANGLE_SENSOR == ANGLE_SENSOR_<PART>
 * so the unselected backends compile to nothing (no duplicate symbols). The
 * sensor-independent layer (angle_sensor.c) calls only these functions.
 */

/* Initialise the sensor bus and device. */
void AngleSensorBackendInit(void);

/* Read one raw angle count. Returns 1 on success, 0 on a bus/read failure. */
uint8_t AngleSensorBackendReadRawCount(uint16_t *rawCount);

/* Counts per full 360deg revolution (e.g. 16384 for a 14-bit sensor, 65536 for
 * a 16-bit sensor). Used to convert a raw count to raw degrees. */
float AngleSensorBackendCountsPerRev(void);

/* Diagnostics (bring-up builds). */
uint8_t AngleSensorBackendIdleLines(void);
uint8_t AngleSensorBackendProbeAddr(uint8_t addr7);

#endif /* ANGLE_SENSOR_BACKEND_H */
