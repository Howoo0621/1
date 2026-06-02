#include <stdio.h>
#include "esp_log.h"
#include "driver/i2c.h"

static const char *TAG = "MT6701_DEMO";

// I2C 配置参数
#define I2C_MASTER_SCL_IO           18        // 自定义 SCL 引脚
#define I2C_MASTER_SDA_IO           17        // 自定义 SDA 引脚
#define I2C_MASTER_NUM              I2C_NUM_0 
#define I2C_MASTER_FREQ_HZ          400000   // 400kHz
#define MT6701_ADDR                 0x06     // 传感器 I2C 地址
#define MT6701_REG_ANGLE_MSB        0x03     // 角度高 8 位寄存器

/**
 * @brief 初始化 I2C 总线
 */
static esp_err_t i2c_master_init(void) {
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_MASTER_FREQ_HZ,
    };
    i2c_param_config(I2C_MASTER_NUM, &conf);
    return i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);
}

/**
 * @brief 从 MT6701 读取 14位 角度数据
 */
float mt6701_get_angle() {
    uint8_t data[2];
    
    // 1. 写入寄存器起始地址 0x03
    // 2. 读取连续的两个字节 (0x03 和 0x04)
    esp_err_t err = i2c_master_write_read_device(I2C_MASTER_NUM, MT6701_ADDR, 
                                                 (uint8_t[]){MT6701_REG_ANGLE_MSB}, 1, 
                                                 data, 2, pdMS_TO_TICKS(100));

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C Read Failed: %s", esp_err_to_name(err));
        return -1.0f;
    }

    // MT6701 数据手册：角度为 14 位
    // data[0] 是高 8 位，data[1] 的高 6 位是低位数据
    uint32_t raw_data = (data[0] << 6) | (data[1] >> 2);
    
    // 转换为 0-360 度
    // 公式: Angle = Raw * 360 / 2^14
    float angle = (float)raw_data * 360.0f / 16384.0f;
    return angle;
}

void app_main(void) {
    // 初始化 I2C
    ESP_ERROR_CHECK(i2c_master_init());
    ESP_LOGI(TAG, "I2C initialized successfully");

    while (1) {
        float angle = mt6701_get_angle();
        if (angle >= 0) {
            printf("Current Angle: %.2f°\n", angle);
        }
        vTaskDelay(pdMS_TO_TICKS(100)); // 每 100ms 读取一次
    }
}