#pragma once

#include <stdint.h>

/*
 * Sine-curve mapping between the normal operating angle (ANGLE_OP_MIN~ANGLE_OP_MAX)
 * and the host height value (0~254).
 * A margin of ANGLE_LIMIT_MARGIN_REV_DEG / ANGLE_LIMIT_MARGIN_FWD_DEG is reserved
 * at each end to keep commands off the mechanical limits.
 */

/** @brief Minimum host height command value. */
#define HEIGHT_CMD_MIN  0

/** @brief Maximum host height command value. */
#define HEIGHT_CMD_MAX  254

/** @brief Map a mechanical angle (degrees) to the 8-bit height value [0, 254] reported/sent. */
int height_from_angle(float angle_deg);

/** @brief Convert an 8-bit height value [0, 254] back to the mechanical target angle (degrees). */
float angle_from_height(int height);

/** @brief sin(75 deg), used for normalization. */
float height_sin_max(void);
