#include "app/angle_calibration.h"
#include "app/app_config.h"
#include "hal/hal_pwm.h"
#include "hal/hal_encoder.h"
#include "hal/hal_os.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <math.h>

static const char *TAG = "ANGLE_CAL";

static angle_cal_notify_fn s_notify = NULL;

#define CALIB_NVS_NAMESPACE     "storage"
#define CALIB_NVS_MAGIC_KEY     "cal_magic"
#define CALIB_NVS_REVERSE_KEY   "cal_rev_x100"
#define CALIB_NVS_FORWARD_KEY   "cal_fwd_x100"
#define CALIB_NVS_MAGIC_VALUE   0x43414C31
#define CALIB_NVS_SCALE         100.0f

static nvs_handle_t s_nvs_handle;
static bool s_nvs_open = false;

static int32_t angle_to_storage(float angle)
{
    return (int32_t)lroundf(angle * CALIB_NVS_SCALE);
}

static float storage_to_angle(int32_t value)
{
    return (float)value / CALIB_NVS_SCALE;
}

void angle_calibration_set_notify(angle_cal_notify_fn fn)
{
    s_notify = fn;
}

static float signed_raw_span(float raw_from, float raw_to)
{
    float delta = raw_to - raw_from;
    while (delta > 180.0f) {
        delta -= 360.0f;
    }
    while (delta < -180.0f) {
        delta += 360.0f;
    }
    return fabsf(delta);
}

static void notify_phase(angle_cal_notify_phase_t phase,
                         float raw_forward,
                         float raw_reverse,
                         float raw_span)
{
    if (s_notify != NULL) {
        s_notify(phase, raw_forward, raw_reverse, raw_span);
    }
}

void angle_calibration_storage_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return;
    }

    err = nvs_open(CALIB_NVS_NAMESPACE, NVS_READWRITE, &s_nvs_handle);
    if (err == ESP_OK) {
        s_nvs_open = true;
    } else {
        ESP_LOGE(TAG, "NVS open failed: %s", esp_err_to_name(err));
    }
}

static bool save_calibration(float raw_at_reverse_limit, float raw_at_forward_limit)
{
    if (!s_nvs_open) {
        return false;
    }

    esp_err_t err = nvs_set_i32(s_nvs_handle, CALIB_NVS_REVERSE_KEY, angle_to_storage(raw_at_reverse_limit));
    if (err == ESP_OK) {
        err = nvs_set_i32(s_nvs_handle, CALIB_NVS_FORWARD_KEY, angle_to_storage(raw_at_forward_limit));
    }
    if (err == ESP_OK) {
        err = nvs_set_i32(s_nvs_handle, CALIB_NVS_MAGIC_KEY, CALIB_NVS_MAGIC_VALUE);
    }
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs_handle);
    }

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Calibration saved to NVS: reverse=%.2f, forward=%.2f",
                 raw_at_reverse_limit, raw_at_forward_limit);
        return true;
    }

    ESP_LOGE(TAG, "Failed to save calibration to NVS: %s", esp_err_to_name(err));
    return false;
}

static bool load_calibration(void)
{
    if (!s_nvs_open) {
        return false;
    }

    int32_t magic = 0;
    int32_t reverse_x100 = 0;
    int32_t forward_x100 = 0;

    if (nvs_get_i32(s_nvs_handle, CALIB_NVS_MAGIC_KEY, &magic) != ESP_OK ||
        magic != CALIB_NVS_MAGIC_VALUE) {
        return false;
    }
    if (nvs_get_i32(s_nvs_handle, CALIB_NVS_REVERSE_KEY, &reverse_x100) != ESP_OK ||
        nvs_get_i32(s_nvs_handle, CALIB_NVS_FORWARD_KEY, &forward_x100) != ESP_OK) {
        return false;
    }

    float raw_at_reverse_limit = storage_to_angle(reverse_x100);
    float raw_at_forward_limit = storage_to_angle(forward_x100);

    bool ok = hal_encoder_set_angle_map(raw_at_reverse_limit, raw_at_forward_limit,
                                        ANGLE_CALIB_REVERSE_LIMIT_DEG,
                                        ANGLE_CALIB_FORWARD_LIMIT_DEG);
    if (ok) {
        ESP_LOGI(TAG, "Calibration loaded from NVS: reverse=%.2f, forward=%.2f",
                 raw_at_reverse_limit, raw_at_forward_limit);
    }
    return ok;
}

static bool wait_limit_by_stall(int speed, float *limit_raw)
{
    float last_angle = 0.0f;
    float now_angle = 0.0f;
    uint16_t stall_counter = 0;
    uint32_t elapsed_ms = 0;

    if (hal_encoder_read_raw_angle(&last_angle) != 0) {
        return false;
    }

    hal_pwm_set_speed(speed);

    while (elapsed_ms < ANGLE_CALIB_TIMEOUT_MS) {
        hal_os_delay_ms(CONTROL_LOOP_MS);
        elapsed_ms += CONTROL_LOOP_MS;

        if (hal_encoder_read_raw_angle(&now_angle) != 0) {
            hal_pwm_set_speed(0);
            return false;
        }

        float delta = fabsf(now_angle - last_angle);
        if (elapsed_ms >= ANGLE_CALIB_SETTLE_MS && delta < ANGLE_CALIB_STALL_DELTA_DEG) {
            stall_counter++;
            if (stall_counter >= ANGLE_CALIB_STALL_CYCLES) {
                int reduced_speed = speed / 9;
                hal_pwm_set_speed(reduced_speed);
                ESP_LOGI(TAG, "Stall detected, reducing PWM from %d to %d (1/9 force)", speed, reduced_speed);

                hal_os_delay_ms(200);

                hal_pwm_set_speed(0);
                hal_os_delay_ms(100);
                if (hal_encoder_read_raw_angle(limit_raw) != 0) {
                    return false;
                }
                ESP_LOGI(TAG, "Limit reached: speed=%d, raw=%.2f", speed, *limit_raw);
                return true;
            }
        } else {
            stall_counter = 0;
        }

        last_angle = now_angle;
    }

    hal_pwm_set_speed(0);
    ESP_LOGE(TAG, "Calibration timeout: speed=%d", speed);
    return false;
}

bool angle_calibration_run(void)
{
    float raw_at_forward_limit = 0.0f;
    float raw_at_reverse_limit = 0.0f;

    hal_encoder_clear_angle_map();
    hal_pwm_set_speed(0);
    hal_os_delay_ms(200);

    ESP_LOGI(TAG, "Start angle calibration, motor id=%d", MY_MOTOR_ID);

    if (!wait_limit_by_stall(ANGLE_CALIB_PWM, &raw_at_forward_limit)) {
        ESP_LOGE(TAG, "Forward limit calibration failed");
        return false;
    }
    notify_phase(ANGLE_CAL_NOTIFY_FORWARD_LIMIT, raw_at_forward_limit, 0.0f, 0.0f);

    hal_os_delay_ms(300);

    if (!wait_limit_by_stall(-ANGLE_CALIB_PWM, &raw_at_reverse_limit)) {
        ESP_LOGE(TAG, "Reverse limit calibration failed");
        return false;
    }
    notify_phase(ANGLE_CAL_NOTIFY_REVERSE_LIMIT, 0.0f, raw_at_reverse_limit, 0.0f);

    bool ok = hal_encoder_set_angle_map(raw_at_reverse_limit, raw_at_forward_limit,
                                        ANGLE_CALIB_REVERSE_LIMIT_DEG,
                                        ANGLE_CALIB_FORWARD_LIMIT_DEG);
    if (!ok) {
        return false;
    }

    if (!save_calibration(raw_at_reverse_limit, raw_at_forward_limit)) {
        return false;
    }

    float raw_span = signed_raw_span(raw_at_reverse_limit, raw_at_forward_limit);
    notify_phase(ANGLE_CAL_NOTIFY_DONE, raw_at_forward_limit, raw_at_reverse_limit, raw_span);

    ESP_LOGI(TAG, "Angle calibration done: reverse_raw=%.2f->%.2f, forward_raw=%.2f->%.2f, span=%.2f",
             raw_at_reverse_limit, ANGLE_CALIB_REVERSE_LIMIT_DEG,
             raw_at_forward_limit, ANGLE_CALIB_FORWARD_LIMIT_DEG, raw_span);
    return true;
}

bool angle_calibration_load_or_run(void)
{
    if (load_calibration()) {
        return true;
    }

    ESP_LOGW(TAG, "No valid calibration in NVS, running first-time calibration");
    return angle_calibration_run();
}
