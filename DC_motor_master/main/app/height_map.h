#pragma once

#include <stdint.h>

/*
 * 正常运行角度 (ANGLE_OP_MIN~ANGLE_OP_MAX) 与上位机高度值 (0~254) 的 sin 曲线映射。
 * 两端分别保留 ANGLE_LIMIT_MARGIN_REV_DEG / ANGLE_LIMIT_MARGIN_FWD_DEG，避免命令贴到机械极限。
 */

/** @brief 上位机高度命令最小值。 */
#define HEIGHT_CMD_MIN  0

/** @brief 上位机高度命令最大值。 */
#define HEIGHT_CMD_MAX  254

/** @brief 将机械角度（度）映射为上报/下发的 8bit 高度值 [0, 254]。 */
int height_from_angle(float angle_deg);

/** @brief 将 8bit 高度值 [0, 254] 反算为机械目标角度（度）。 */
float angle_from_height(int height);

/** @brief sin(75°)，用于归一化。 */
float height_sin_max(void);
