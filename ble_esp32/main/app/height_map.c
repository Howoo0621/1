#include "height_map.h"
#include "app_config.h"
#include <math.h>

static float s_sin_op_min = -1.0f;
static float s_sin_op_max = -1.0f;

static void ensure_sin_cache(void)
{
    if (s_sin_op_max < 0.0f) {
        s_sin_op_min = sinf(ANGLE_OP_MIN_DEG * (float)M_PI / 180.0f);
        s_sin_op_max = sinf(ANGLE_OP_MAX_DEG * (float)M_PI / 180.0f);
    }
}

float height_sin_max(void)
{
    ensure_sin_cache();
    return s_sin_op_max;
}

int height_from_angle(float angle_deg)
{
    if (angle_deg < ANGLE_OP_MIN_DEG) {
        angle_deg = ANGLE_OP_MIN_DEG;
    }
    if (angle_deg > ANGLE_OP_MAX_DEG) {
        angle_deg = ANGLE_OP_MAX_DEG;
    }

    ensure_sin_cache();
    float span = s_sin_op_max - s_sin_op_min;
    if (span <= 0.0f) {
        return HEIGHT_CMD_MIN;
    }

    float ratio = (sinf(angle_deg * (float)M_PI / 180.0f) - s_sin_op_min) / span;
    if (ratio < 0.0f) {
        ratio = 0.0f;
    }
    if (ratio > 1.0f) {
        ratio = 1.0f;
    }

    int height = (int)lroundf((float)HEIGHT_CMD_MAX * ratio);
    if (height < HEIGHT_CMD_MIN) {
        height = HEIGHT_CMD_MIN;
    }
    if (height > HEIGHT_CMD_MAX) {
        height = HEIGHT_CMD_MAX;
    }
    return height;
}

float angle_from_height(int height)
{
    if (height < HEIGHT_CMD_MIN) {
        height = HEIGHT_CMD_MIN;
    }
    if (height > HEIGHT_CMD_MAX) {
        height = HEIGHT_CMD_MAX;
    }

    if (height == HEIGHT_CMD_MIN) {
        return ANGLE_OP_MIN_DEG;
    }
    if (height == HEIGHT_CMD_MAX) {
        return ANGLE_OP_MAX_DEG;
    }

    ensure_sin_cache();
    float span = s_sin_op_max - s_sin_op_min;
    if (span <= 0.0f) {
        return ANGLE_OP_MIN_DEG;
    }

    float ratio = (float)height / (float)HEIGHT_CMD_MAX;
    float sin_val = s_sin_op_min + ratio * span;
    if (sin_val > s_sin_op_max) {
        sin_val = s_sin_op_max;
    }

    return asinf(sin_val) * 180.0f / (float)M_PI;
}
