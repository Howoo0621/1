/**
 * @file hal_encoder_esp32.c
 * @brief ESP32 MT6701 磁编码器 I2C 驱动实现
 *
 * 使用 ESP32 I2C Master 驱动读取 MT6701 14位角度数据。
 * MT6701 通过 I2C 接口提供 0-16383 的原始角度值，对应 0-360 度。
 */

#include "hal/hal_encoder.h"
#include "driver/i2c.h"
#include "esp_log.h"
#include "app/app_config.h"
#include <math.h>

static const char *TAG = "HAL_ENCODER";

static bool s_last_read_ok = false;
static uint8_t s_error_count = 0;
static uint16_t s_last_raw_count = 0;

static bool s_angle_map_valid = false;
static float s_raw_at_min = 0.0f;
static float s_raw_at_max = 0.0f;
static float s_mapped_min = 0.0f;
static float s_mapped_max = 0.0f;
static float s_raw_span = 1.0f;

static float signed_angle_delta(float from_angle, float to_angle)
{
    float delta = to_angle - from_angle;
    while (delta > 180.0f) delta -= 360.0f;
    while (delta < -180.0f) delta += 360.0f;
    return delta;
}

static float clampf_local(float value, float min_value, float max_value)
{
    if (value < min_value) return min_value;
    if (value > max_value) return max_value;
    return value;
}

static float map_raw_angle(float raw_angle)
{
    if (!s_angle_map_valid) {
        return raw_angle;
    }

    float ratio = signed_angle_delta(s_raw_at_min, raw_angle) / s_raw_span;
    ratio = clampf_local(ratio, 0.0f, 1.0f);
    return s_mapped_min + ratio * (s_mapped_max - s_mapped_min);
}

int hal_encoder_init(void)
{
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = MT6701_SDA_PIN,
        .scl_io_num = MT6701_SCL_PIN,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = MT6701_I2C_FREQ_HZ,
    };

    esp_err_t err = i2c_param_config(MT6701_I2C_PORT, &conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C param config failed: %s", esp_err_to_name(err));
        return -1;
    }

    err = i2c_driver_install(MT6701_I2C_PORT, conf.mode, 0, 0, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C driver install failed: %s", esp_err_to_name(err));
        return -1;
    }

    s_last_read_ok = false;
    s_error_count = 0;
    hal_encoder_clear_angle_map();

    ESP_LOGI(TAG, "MT6701 encoder initialized on I2C port %d, SDA=%d, SCL=%d, freq=%d Hz",
             MT6701_I2C_PORT, MT6701_SDA_PIN, MT6701_SCL_PIN, MT6701_I2C_FREQ_HZ);

    return 0;
}

int hal_encoder_read_raw_angle(float *angle)
{
    if (angle == NULL) {
        return -1;
    }

    uint8_t data[2] = {0};
    esp_err_t err = i2c_master_write_read_device(MT6701_I2C_PORT, MT6701_I2C_ADDR,
                                                 (uint8_t[]){MT6701_ANGLE_REG}, 1,
                                                 data, 2, pdMS_TO_TICKS(MT6701_I2C_TIMEOUT_MS));

    if (err != ESP_OK) {
        s_last_read_ok = false;
        s_error_count++;
        if (s_error_count <= 3) {
            ESP_LOGW(TAG, "MT6701 read failed (count=%d): %s", s_error_count, esp_err_to_name(err));
        }
        return -1;
    }

    uint16_t raw_count = ((uint16_t)data[0] << 6) | (data[1] >> 2);
    s_last_raw_count = raw_count;
    float raw_angle = ((float)raw_count / 16384.0f) * 360.0f;

    if (raw_angle < 0.0f) raw_angle = 0.0f;
    if (raw_angle >= 360.0f) raw_angle = 359.99f;

    if (!s_last_read_ok) {
        ESP_LOGI(TAG, "MT6701 read recovered, angle=%.2f deg (raw=%d)", raw_angle, raw_count);
    }

    s_last_read_ok = true;
    s_error_count = 0;
    *angle = raw_angle;
    return 0;
}

int hal_encoder_read_angle(float *angle)
{
    float raw_angle = 0.0f;
    if (hal_encoder_read_raw_angle(&raw_angle) != 0) {
        return -1;
    }

    *angle = map_raw_angle(raw_angle);
    return 0;
}

bool hal_encoder_set_angle_map(float raw_at_min, float raw_at_max,
                               float mapped_min, float mapped_max)
{
    float span = signed_angle_delta(raw_at_min, raw_at_max);
    if (fabsf(span) < ANGLE_CALIB_MIN_RAW_SPAN) {
        s_angle_map_valid = false;
        ESP_LOGE(TAG, "Angle map span too small: min_raw=%.2f, max_raw=%.2f", raw_at_min, raw_at_max);
        return false;
    }

    s_raw_at_min = raw_at_min;
    s_raw_at_max = raw_at_max;
    s_mapped_min = mapped_min;
    s_mapped_max = mapped_max;
    s_raw_span = span;
    s_angle_map_valid = true;

    ESP_LOGI(TAG, "Angle map enabled: raw %.2f -> %.2f maps to %.2f -> %.2f",
             s_raw_at_min, s_raw_at_max, s_mapped_min, s_mapped_max);
    return true;
}

void hal_encoder_clear_angle_map(void)
{
    s_angle_map_valid = false;
    s_raw_at_min = 0.0f;
    s_raw_at_max = 0.0f;
    s_mapped_min = 0.0f;
    s_mapped_max = 0.0f;
    s_raw_span = 1.0f;
}

bool hal_encoder_angle_map_is_valid(void)
{
    return s_angle_map_valid;
}

bool hal_encoder_last_read_ok(void)
{
    return s_last_read_ok;
}

uint8_t hal_encoder_get_error_count(void)
{
    return s_error_count;
}

void hal_encoder_reset_error_count(void)
{
    s_error_count = 0;
}

uint16_t hal_encoder_get_last_raw_count(void)
{
    return s_last_raw_count;
}
