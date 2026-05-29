/**
 * @file hal_adc_esp32.c
 * @brief ESP32 ADC 驱动实现
 *
 * 使用 ESP32 ADC Oneshot 驱动 + 线性校准方案，
 * 读取角度传感器（电位器）的电压值。
 */

#include "hal/hal_adc.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "app/app_config.h"

static const char *TAG = "HAL_ADC";

static adc_oneshot_unit_handle_t s_adc_handle = NULL;
static adc_cali_handle_t        s_cali_handle = NULL;
static bool                     s_last_read_ok = false;

int hal_adc_init(void)
{
    adc_oneshot_unit_init_cfg_t adc_cfg = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&adc_cfg, &s_adc_handle));

    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten    = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc_handle, ADC_SENSOR_CHANNEL, &chan_cfg));

    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id  = ADC_UNIT_1,
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali_handle));

    ESP_LOGI(TAG, "ADC initialized, channel=%d", ADC_SENSOR_CHANNEL);
    return 0;
}

int hal_adc_read_mv(void)
{
    int raw = 0, mv = 0;
    s_last_read_ok = false;

    if (adc_oneshot_read(s_adc_handle, ADC_SENSOR_CHANNEL, &raw) != ESP_OK) {
        return 0;
    }
    if (adc_cali_raw_to_voltage(s_cali_handle, raw, &mv) != ESP_OK) {
        return 0;
    }

    s_last_read_ok = true;
    return mv;
}

bool hal_adc_last_read_ok(void)
{
    return s_last_read_ok;
}
