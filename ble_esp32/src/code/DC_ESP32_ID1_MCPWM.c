#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/mcpwm_prelude.h"
#include "driver/twai.h" 
#include "driver/uart.h" 
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include <string.h>
#include "driver/gpio.h"
#include "led_strip.h"   
#include "nvs_flash.h"
#include "nvs.h"
#include "app_config.h"

static const char *TAG = "GATEWAY_CTRL";

#define MY_MOTOR_ID       0x01 
#define UART_PORT_NUM     UART_NUM_0 

#define MOTOR_PIN_A       16
#define MOTOR_PIN_B       15
#define ADC_CHAN          ADC_CHANNEL_6
#define CAN_TX_PIN        5             
#define CAN_RX_PIN        4             
#define LED_GREEN_PIN     48              

#define V_MIN             0.0f
#define V_MAX             3137.0f       
#define ANGLE_AT_VMAX     340.0f        
#define ALLOW_ERROR       1.5f          
#define CONTROL_LOOP_MS   10            

// 【新增】默认限速 80% (8000/10000)
#define DEFAULT_MAX_SPEED 8000   
//#define MIN_PWM           4500       //PWM 死区补偿        

#define LEDC_MODE         LEDC_LOW_SPEED_MODE
#define LEDC_CHAN_A       LEDC_CHANNEL_0
#define LEDC_CHAN_B       LEDC_CHANNEL_1
#define LEDC_TIMER        LEDC_TIMER_0
#define LEDC_RES          LEDC_TIMER_10_BIT

// 【新增】MCPWM 核心控制句柄
mcpwm_timer_handle_t timer = NULL;
mcpwm_oper_handle_t oper = NULL;
mcpwm_cmpr_handle_t cmpr = NULL;
mcpwm_gen_handle_t gena = NULL;
mcpwm_gen_handle_t genb = NULL;

adc_oneshot_unit_handle_t adc1_handle;
adc_cali_handle_t adc_cali_handle = NULL;
led_strip_handle_t led_strip;

// 【新增】系统动态配置参数 (RAM中运行，ROM中保存)
float cfg_max_diff = 20.0f; // 相邻最大角度差
int cfg_async_delay = 50;   // 异步启动延时(毫秒)
int cfg_min_pwm = 4500;  // 死区补偿最小值，默认 4500
int cfg_timeout_s = 6;    // 超时保护时间， 默认6秒
int cfg_report_s = 1;     // 上报频率， 默认1秒

float Kp = 500.0f;         
float Kd = 50.0f;          
float previous_error = 0.0f;
// --- 新增：绝对超时保护变量 ---
#define MAX_MOTION_TIME_MS 6000 // 最大允许运动时间：6000毫秒 (6秒)
uint32_t timeout_counter = 0;   // 超时计数器

uint8_t current_sub_mode = 1;      
float target_angle = 0.0f;         
float ideal_angle = 0.0f;          
int16_t current_set_speed = 0;     
int16_t actual_pwm_output = 0;     

// 【新增】用于记录上一次接收到的有效时间戳
long long last_valid_timestamp = 0;

float start_angle = 0.0f;
uint16_t expected_time_ms = 0;
uint16_t elapsed_time_ms = 0;
uint8_t motor_status_code = 0; 
uint8_t led_blink_timer = 0;
uint16_t stall_counter = 0; // 新增：堵转检测计数器

void motor_set_speed(int speed);
float get_current_angle();
void send_feedback_frame(uint8_t base_mode, uint8_t status_code);

void uart_init_config() {
    uart_config_t uart_config = {
        .baud_rate = 115200, .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(UART_PORT_NUM, 1024, 0, 0, NULL, 0);
    uart_param_config(UART_PORT_NUM, &uart_config);
}

// --- 从 ROM 读取配置 ---
void load_system_config() {
    nvs_handle_t my_handle;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    if (nvs_open("storage", NVS_READWRITE, &my_handle) == ESP_OK) {
        int32_t diff_int = 20; 
        if (nvs_get_i32(my_handle, "max_diff", &diff_int) == ESP_OK) { // 相邻电机限制角度差
            cfg_max_diff = (float)diff_int;
        }
        nvs_get_i32(my_handle, "async_delay", (int32_t*)&cfg_async_delay); //异步动作延时
        nvs_get_i32(my_handle, "min_pwm", (int32_t*)&cfg_min_pwm); //PWM死区补偿最小值
        nvs_get_i32(my_handle, "timeout_s", (int32_t*)&cfg_timeout_s); //超时保护时间
        nvs_get_i32(my_handle, "report_s", (int32_t*)&cfg_report_s); //上报频率
        nvs_close(my_handle);
    }
}

// --- 保存配置到 ROM ---
void save_system_config() {
    nvs_handle_t my_handle;
    if (nvs_open("storage", NVS_READWRITE, &my_handle) == ESP_OK) {
        nvs_set_i32(my_handle, "max_diff", (int32_t)cfg_max_diff);
        nvs_set_i32(my_handle, "async_delay", (int32_t)cfg_async_delay);
        nvs_set_i32(my_handle, "min_pwm", cfg_min_pwm);
        nvs_set_i32(my_handle, "timeout_s", cfg_timeout_s);
        nvs_set_i32(my_handle, "report_s", cfg_report_s);
        nvs_commit(my_handle);
        nvs_close(my_handle);
    }
}

void hardware_init() {
    // ledc_timer_config_t timer_cfg = {
    //     .speed_mode = LEDC_MODE, .timer_num = LEDC_TIMER,
    //     .duty_resolution = LEDC_RES, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK
    // };
    // ledc_timer_config(&timer_cfg);

    // ledc_channel_config_t chan_a = {
    //     .speed_mode = LEDC_MODE, .channel = LEDC_CHAN_A, .timer_sel = LEDC_TIMER,
    //     .gpio_num = MOTOR_PIN_A, .duty = 0, .hpoint = 0
    // };
    // ledc_channel_config(&chan_a);

    // ledc_channel_config_t chan_b = {
    //     .speed_mode = LEDC_MODE, .channel = LEDC_CHAN_B, .timer_sel = LEDC_TIMER,
    //     .gpio_num = MOTOR_PIN_B, .duty = 0, .hpoint = 0
    // };
    // ledc_channel_config(&chan_b);
    mcpwm_timer_config_t timer_config = {
        .group_id = 0,
        .clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000, // 定时器内部时钟 10MHz
        .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
        .period_ticks = 2000,      // 10M / 2000 = 5000Hz (5kHz PWM)
    };
    ESP_ERROR_CHECK(mcpwm_new_timer(&timer_config, &timer));

    // ==========================================
    // 2. 初始化操作器与比较器
    // ==========================================
    mcpwm_operator_config_t operator_config = {
        .group_id = 0, // 绑定到同一个组
    };
    ESP_ERROR_CHECK(mcpwm_new_operator(&operator_config, &oper));
    ESP_ERROR_CHECK(mcpwm_operator_connect_timer(oper, timer));

    mcpwm_comparator_config_t comparator_config = {
        .flags.update_cmp_on_tez = true,
    };
    ESP_ERROR_CHECK(mcpwm_new_comparator(oper, &comparator_config, &cmpr));

    // ==========================================
    // 3. 初始化发生器 (绑定 GPIO 引脚)
    // ==========================================
    mcpwm_generator_config_t gena_config = { .gen_gpio_num = MOTOR_PIN_A };
    mcpwm_generator_config_t genb_config = { .gen_gpio_num = MOTOR_PIN_B };
    ESP_ERROR_CHECK(mcpwm_new_generator(oper, &gena_config, &gena));
    ESP_ERROR_CHECK(mcpwm_new_generator(oper, &genb_config, &genb));

    // 【可选】配置硬件死区时间 (如果你的驱动芯片内部没有自带死区保护)
    // mcpwm_dead_time_config_t dt_config = {
    //     .posedge_delay_ticks = 10, // 上升沿延迟 1微秒 (在10MHz下)
    // };
    // ESP_ERROR_CHECK(mcpwm_generator_set_dead_time(gena, gena, &dt_config));

    // 初始化时强制两路输出低电平（电机刹车/停止）
    ESP_ERROR_CHECK(mcpwm_generator_set_force_level(gena, 0, true));
    ESP_ERROR_CHECK(mcpwm_generator_set_force_level(genb, 0, true));

    // 启动定时器
    ESP_ERROR_CHECK(mcpwm_timer_enable(timer));
    ESP_ERROR_CHECK(mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP));

    adc_oneshot_unit_init_cfg_t adc_cfg = { .unit_id = ADC_UNIT_1 };
    adc_oneshot_new_unit(&adc_cfg, &adc1_handle);
    adc_oneshot_chan_cfg_t chan_cfg = { .bitwidth = ADC_BITWIDTH_DEFAULT, .atten = ADC_ATTEN_DB_12 };
    adc_oneshot_config_channel(adc1_handle, ADC_CHAN, &chan_cfg);
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHAN, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT
    };
    adc_cali_create_scheme_curve_fitting(&cali_cfg, &adc_cali_handle);

    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX_PIN, CAN_RX_PIN, TWAI_MODE_NORMAL);
    // ==========================================
    // 手动覆盖默认的队列长度
    // ==========================================
    g_config.rx_queue_len = 50;  // 将接收队列容量扩大到 50（默认是 5）
    g_config.tx_queue_len = 20;  // 建议将发送队列也适当扩大（默认是 5）
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_50KBITS(); 
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL(); 
    ESP_ERROR_CHECK(twai_driver_install(&g_config, &t_config, &f_config));
    ESP_ERROR_CHECK(twai_start());

    led_strip_config_t strip_config = { .strip_gpio_num = LED_GREEN_PIN, .max_leds = 1 };
    led_strip_rmt_config_t rmt_config = { .resolution_hz = 10 * 1000 * 1000, .flags.with_dma = false };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_config, &rmt_config, &led_strip));
    led_strip_clear(led_strip); 
    uart_init_config();
}

void motor_set_speed(int speed) {
    // if (speed > 10000) speed = 10000;
    // if (speed < -10000) speed = -10000;
    // actual_pwm_output = speed; 
    // int duty = (abs(speed) * 1023) / 10000; 

    // if (speed > 0) {
    //     ledc_set_duty(LEDC_MODE, LEDC_CHAN_A, duty); ledc_set_duty(LEDC_MODE, LEDC_CHAN_B, 0);
    // } else if (speed < 0) {
    //     ledc_set_duty(LEDC_MODE, LEDC_CHAN_A, 0); ledc_set_duty(LEDC_MODE, LEDC_CHAN_B, duty);
    // } else {
    //     ledc_set_duty(LEDC_MODE, LEDC_CHAN_A, 0); ledc_set_duty(LEDC_MODE, LEDC_CHAN_B, 0);
    // }
    // ledc_update_duty(LEDC_MODE, LEDC_CHAN_A); ledc_update_duty(LEDC_MODE, LEDC_CHAN_B);
    if (speed > 10000) speed = 10000;
    if (speed < -10000) speed = -10000;
    actual_pwm_output = speed; 

    // 映射速度到定时器 Tick 数值：0~10000 映射到 0~2000 ticks
    uint32_t compare_val = (abs(speed) * 2000) / 10000; 
    ESP_ERROR_CHECK(mcpwm_comparator_set_compare_value(cmpr, compare_val));

    if (speed > 0) {
        // 正转：A引脚输出PWM，B引脚拉低
        mcpwm_generator_set_force_level(genb, 0, true);   // 强制 B 引脚输出低电平
        mcpwm_generator_set_force_level(gena, -1, true);  // 取消 A 引脚的强制电平
        
        // 配置 A 引脚的波形：计数器归零时拉高，达到比较值时拉低
        mcpwm_generator_set_action_on_timer_event(gena, 
            MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH));
        mcpwm_generator_set_action_on_compare_event(gena, 
            MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, cmpr, MCPWM_GEN_ACTION_LOW));
            
    } else if (speed < 0) {
        // 反转：B引脚输出PWM，A引脚拉低
        mcpwm_generator_set_force_level(gena, 0, true);   // 强制 A 引脚输出低电平
        mcpwm_generator_set_force_level(genb, -1, true);  // 取消 B 引脚的强制电平
        
        mcpwm_generator_set_action_on_timer_event(genb, 
            MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH));
        mcpwm_generator_set_action_on_compare_event(genb, 
            MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, cmpr, MCPWM_GEN_ACTION_LOW));
            
    } else {
        // 停止：双路强制拉低
        mcpwm_generator_set_force_level(gena, 0, true);
        mcpwm_generator_set_force_level(genb, 0, true);
    }
}

float get_current_angle() {
    int raw, mv;
    adc_oneshot_read(adc1_handle, ADC_CHAN, &raw);
    adc_cali_raw_to_voltage(adc_cali_handle, raw, &mv);
    float angle = ((float)mv - V_MIN) / (V_MAX - V_MIN) * ANGLE_AT_VMAX;
    if (angle < 0) angle = 0;
    if (angle > ANGLE_AT_VMAX) angle = ANGLE_AT_VMAX;
    return angle;
}

void send_feedback_frame(uint8_t base_mode, uint8_t status_code) {
    twai_message_t tx_msg;
    tx_msg.extd = 0; tx_msg.rtr = 0;  
    tx_msg.identifier = MY_MOTOR_ID; 
    tx_msg.data_length_code = 8;
    tx_msg.data[0] = (status_code << 5) | ((current_sub_mode & 0x03) << 2) | (base_mode & 0x03);
    tx_msg.data[1] = 0;
    uint16_t pos_raw = (uint16_t)((get_current_angle() / 360.0f) * 65535.0f);
    tx_msg.data[2] = (pos_raw >> 8) & 0xFF; tx_msg.data[3] = pos_raw & 0xFF;
    tx_msg.data[4] = (actual_pwm_output >> 8) & 0xFF; tx_msg.data[5] = actual_pwm_output & 0xFF;
    tx_msg.data[6] = 0; tx_msg.data[7] = 0;
    twai_transmit(&tx_msg, pdMS_TO_TICKS(10));
}

// --- 核心：处理串口指令并分发 ---
// 注意：第一个参数改为了 long long (64位整数) 用来接收时间戳
void execute_gateway_commands(long long ts, float a1, float a2, float a3, float a4, float a5, float current_limit) {
    
    // 1. 时间戳乱序与过期校验
    if (last_valid_timestamp != 0 && ts <= last_valid_timestamp) {
        led_strip_set_pixel(led_strip, 0, 150, 0, 0); led_strip_refresh(led_strip); led_blink_timer = 10;
        printf("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"Timestamp expired\"}\n");
        return;
    }
    last_valid_timestamp = ts;

    // 2. 角度范围严格限制 (ANGLE_CMD_MIN ~ ANGLE_CMD_MAX)，-1.0 表示忽略该电机
    if ((a1 != -1.0f && (a1 < ANGLE_CMD_MIN || a1 > ANGLE_CMD_MAX)) ||
        (a2 != -1.0f && (a2 < ANGLE_CMD_MIN || a2 > ANGLE_CMD_MAX)) ||
        (a3 != -1.0f && (a3 < ANGLE_CMD_MIN || a3 > ANGLE_CMD_MAX)) ||
        (a4 != -1.0f && (a4 < ANGLE_CMD_MIN || a4 > ANGLE_CMD_MAX)) ||
        (a5 != -1.0f && (a5 < ANGLE_CMD_MIN || a5 > ANGLE_CMD_MAX))) {
        
        led_strip_set_pixel(led_strip, 0, 150, 0, 0); led_strip_refresh(led_strip); led_blink_timer = 10;
        printf("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"Angle out of range\"}\n");
        return; 
    }

    // ==========================================
    //  机械结构：相邻电机角度差限位保护
    // ==========================================
    float target_angles[5] = {a1, a2, a3, a4, a5};
    for (int i = 0; i < 4; i++) {
        // 只有当两个相邻电机都有合法目标值时，才进行计算
        if (target_angles[i] != -1.0f && target_angles[i+1] != -1.0f) {
            if (fabs(target_angles[i] - target_angles[i+1]) > current_limit) {
                led_strip_set_pixel(led_strip, 0, 150, 0, 0); led_strip_refresh(led_strip); led_blink_timer = 10;
                printf("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"Adjacent limit exceeded! Max diff is %.1f\"}\n", current_limit);
                return; // 直接拒绝执行整组动作
            }
        }
    }

    led_strip_set_pixel(led_strip, 0, 0, 0, 150); led_strip_refresh(led_strip); led_blink_timer = 5;

    
    
    // 3. 消化 1 号自己的数据 (如果不是 -1 才执行)
    if (a1 != -1.0f) {
        target_angle = a1;
        ideal_angle = target_angle; 
        current_sub_mode = 1;       
        current_set_speed = DEFAULT_MAX_SPEED; 
        motor_status_code = 1;      
        previous_error = target_angle - get_current_angle();
        stall_counter = 0; // 重置堵转计数器
        timeout_counter = 0; // 收到新指令，重置超时倒计时！
    }
    
    // 4. 将剩余 4 个角度打包下发 (如果不是 -1 才下发 CAN)
    //float target_angles[4] = {a2, a3, a4, a5};
    for (int i = 1; i < 5; i++) {
        if (target_angles[i] == -1.0f) continue; // 遇到 -1 直接跳过，不发总线

        uint8_t target_id = i + 1; 
        twai_message_t tx_msg;
        tx_msg.extd = 0; tx_msg.rtr = 0; tx_msg.data_length_code = 8; tx_msg.identifier = 0x000; 

        tx_msg.data[0] = 0x05; tx_msg.data[1] = target_id; 
        uint16_t pos_raw = (uint16_t)((target_angles[i] / 360.0f) * 65535.0f);
        tx_msg.data[2] = (pos_raw >> 8) & 0xFF; tx_msg.data[3] = pos_raw & 0xFF;
        tx_msg.data[4] = (DEFAULT_MAX_SPEED >> 8) & 0xFF; tx_msg.data[5] = DEFAULT_MAX_SPEED & 0xFF;
        tx_msg.data[6] = 0; tx_msg.data[7] = 0;

        // 异步执行：使用动态参数，错开每一个电机的启动
        if (cfg_async_delay > 0) {
            vTaskDelay(pdMS_TO_TICKS(cfg_async_delay)); 
        }
        twai_transmit(&tx_msg, pdMS_TO_TICKS(5)); 
        //加上 1 毫秒的延时，让总线波形回落，给末端节点留出硬件解析和 ACK 确认的时间
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

// --- 独立线程：专门读取串口 ---
void uart_rx_task(void *arg) {
    uint8_t data[256];
    char line_buf[256];
    int line_pos = 0;

    while (1) {
        int len = uart_read_bytes(UART_PORT_NUM, data, sizeof(data) - 1, pdMS_TO_TICKS(10));
        for (int i = 0; i < len; i++) {
            if (data[i] == '\n' || data[i] == '\r') {
                if (line_pos > 0) {
                    line_buf[line_pos] = '\0';
                    
                    // 1. 拦截 急停 指令
                    if (strstr(line_buf, "\"action\":\"estop\"") != NULL || strstr(line_buf, "\"action\": \"estop\"") != NULL) {
                        motor_set_speed(0);
                        current_sub_mode = 0; current_set_speed = 0; motor_status_code = 0; 
                        
                        twai_message_t tx_msg;
                        tx_msg.extd = 0; tx_msg.rtr = 0; tx_msg.data_length_code = 8; tx_msg.identifier = 0x000;
                        tx_msg.data[0] = 0x03; tx_msg.data[1] = 0x00; 
                        for(int j=2; j<8; j++) tx_msg.data[j] = 0;
                        twai_transmit(&tx_msg, pdMS_TO_TICKS(5));
                        
                        printf("{\"motor\":\"DC\", \"status\":\"estop_triggered\"}\n");
                        line_pos = 0;
                        continue; 
                    }

                    // 2. 【新增】拦截 查询 位置指令
                    if (strstr(line_buf, "\"action\":\"query\"") != NULL || strstr(line_buf, "\"action\": \"query\"") != NULL) {
                        // 1 号电机主动上报自己的位置
                        printf("{\"motor\":\"DC\", \"id\":%d, \"status\":\"queried\", \"pos\":%.2f}\n", MY_MOTOR_ID, get_current_angle());
                        
                        // 向总线广播“查询帧”，催促 2~5 号上报
                        twai_message_t tx_msg;
                        tx_msg.extd = 0; tx_msg.rtr = 0; tx_msg.data_length_code = 8; tx_msg.identifier = 0x000;
                        tx_msg.data[0] = 0x00; // Base Mode = 0x00 (查询)
                        tx_msg.data[1] = 0x00; // 广播给所有人
                        for(int j=2; j<8; j++) tx_msg.data[j] = 0;
                        twai_transmit(&tx_msg, pdMS_TO_TICKS(5));
                        
                        line_pos = 0;
                        continue; 
                    }

                    // 【新增】拦截 配置指令 (格式: CFG,最大差值,延时毫秒,PWM最小值补偿)
                    if (strncmp(line_buf, "CFG,", 4) == 0) {
                        float new_diff; int new_delay, new_pwm, new_timeout, new_rate;
                        int parsed = sscanf(line_buf, "CFG,%f,%d,%d,%d,%d", &new_diff, &new_delay, &new_pwm, &new_timeout, &new_rate);
                        if (parsed >= 2) {
                            cfg_max_diff = new_diff; cfg_async_delay = new_delay;
                            if (parsed >= 3) cfg_min_pwm = new_pwm;        // Byte 2,3: PWM死区补偿
                            if (parsed >= 4) cfg_timeout_s = new_timeout; // Byte 6: 超时
                            if (parsed >= 5) cfg_report_s = new_rate;    // Byte 7: 汇报率
                            save_system_config();

                            // 立即向 CAN 总线广播新配置
                            twai_message_t cfg_msg = {.identifier = 0x000, .data_length_code = 8, .data = {0x02, 0x00}};
                            cfg_msg.data[2] = (cfg_min_pwm >> 8) & 0xFF; cfg_msg.data[3] = cfg_min_pwm & 0xFF;
                            cfg_msg.data[6] = (uint8_t)cfg_timeout_s;
                            cfg_msg.data[7] = (uint8_t)cfg_report_s; 
                            twai_transmit(&cfg_msg, pdMS_TO_TICKS(5));
                            // ==========================================

                            printf("{\"motor\":\"DC\", \"status\":\"config_updated\", \"max_diff\":%.1f, \"delay\":%d, \"min_pwm\":%d, \"timeout\":%d, \"report_rate\":%d}\n", 
                                cfg_max_diff, cfg_async_delay, cfg_min_pwm, cfg_timeout_s, cfg_report_s);
                        }
                        line_pos = 0;
                        continue; 
                    }

                    // 3. 解析正常控制数据
                    long long ts; float a1, a2, a3, a4, a5; 
                    float dynamic_limit = -1.0f; // 初始化为一个无效值
                    // sscanf 会返回它成功读取到的变量个数
                    int parsed_count = sscanf(line_buf, "%lld,%f,%f,%f,%f,%f,%f", &ts, &a1, &a2, &a3, &a4, &a5, &dynamic_limit);
                    
                    if (parsed_count >= 6) { // 至少要有 6 个基本参数
                        
                        // 核心判断：如果读到了第 7 个参数，并且它大于等于 0，就用它；否则用 ROM 里的 cfg_max_diff
                        float limit_to_apply = (parsed_count == 7 && dynamic_limit >= 0.0f) ? dynamic_limit : cfg_max_diff;
                        
                        execute_gateway_commands(ts, a1, a2, a3, a4, a5, limit_to_apply);
                    }
                    line_pos = 0; 
                }
            } else if (line_pos < sizeof(line_buf) - 1) {
                line_buf[line_pos++] = data[i];
            }
        }
    }
}

// --- 主循环 ---
void app_main(void) {
    vTaskDelay(pdMS_TO_TICKS(MY_MOTOR_ID * 10)); // 启动时错开 10ms * ID 的延时，避免多个电机同时启动时的总线冲突
    load_system_config();
    hardware_init();

    // 延迟500ms，确保从机都已启动完毕
    vTaskDelay(pdMS_TO_TICKS(500)); 
    
    // 上电自动广播存在1号主控板 ROM 里的PWM补偿，超时保护，上报率配置
    twai_message_t sync_msg;
    sync_msg.extd = 0; sync_msg.rtr = 0; sync_msg.data_length_code = 8;
    sync_msg.identifier = 0x000;
    sync_msg.data[0] = 0x02; 
    sync_msg.data[1] = 0x00; 
    sync_msg.data[2] = (cfg_min_pwm >> 8) & 0xFF;
    sync_msg.data[3] = cfg_min_pwm & 0xFF;
    sync_msg.data[4] = 0; 
    sync_msg.data[5] = 0;
    sync_msg.data[6] = (uint8_t)cfg_timeout_s;
    sync_msg.data[7] = (uint8_t)cfg_report_s;
    //for(int i=4; i<8; i++) sync_msg.data[i] = 0;
    twai_transmit(&sync_msg, pdMS_TO_TICKS(5));

    motor_set_speed(0);
    ESP_LOGI(TAG, "Gateway + Node 1 Started. Motor ID: %d", MY_MOTOR_ID);

    xTaskCreate(uart_rx_task, "uart_rx_task", 4096, NULL, 5, NULL);

    uint32_t report_timer = 0;

    while (1) {
        twai_status_info_t status_info;
        if (twai_get_status_info(&status_info) == ESP_OK) {
            if (status_info.state == TWAI_STATE_BUS_OFF) {
                twai_initiate_recovery(); 
            } else if (status_info.state == TWAI_STATE_STOPPED) {
                twai_start(); 
            }
        }

        twai_message_t rx_msg;
        while (twai_receive(&rx_msg, 0) == ESP_OK) {
            if (rx_msg.identifier >= 0x01 && rx_msg.identifier <= 0x05) {
                uint8_t status_code = rx_msg.data[0] >> 5;
                uint16_t pos_raw = (rx_msg.data[2] << 8) | rx_msg.data[3];
                float current_pos = (pos_raw / 65535.0f) * 360.0f;
                
                // 反馈下位机的真实状态
                const char* status_str = "running";
                if (status_code == 2) status_str = "arrived";
                else if (status_code == 0) status_str = "standby";
                else if (status_code == 3) status_str = "stalled"; // 识别到堵转报警

                printf("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"pos\":%.2f}\n", 
                        rx_msg.identifier, status_str, current_pos);
                
                led_strip_set_pixel(led_strip, 0, 0, 100, 0); 
                led_strip_refresh(led_strip);
                led_blink_timer = 3;
            }
        } 

        // 2. 本地电机控制环
        float now_angle = get_current_angle();

        if (motor_status_code == 1) { 
            if (current_sub_mode == 1 || current_sub_mode == 2) {
                if (current_sub_mode == 1) {
                    ideal_angle = target_angle; 
                }
                timeout_counter += CONTROL_LOOP_MS;
                // --- PD 位置环核心 ---
                float error = ideal_angle - now_angle;            
                float derivative = error - previous_error;          

                // 1. 正常到位判定
                if (fabs(target_angle - now_angle) <= ALLOW_ERROR && fabs(derivative) < 0.1f && ideal_angle == target_angle) {
                    motor_set_speed(0);
                    motor_status_code = 2; // 到位
                    stall_counter = 0;     // 清零堵转计数
                    // 发布到位消息（如果是从控，可以通过反馈帧把 status=2 发回给网关）
                    printf("{\"motor\":\"DC\", \"id\":%d, \"status\":\"arrived\", \"pos\":%.2f}\n", MY_MOTOR_ID, now_angle);
                } 
                // 2.  堵转保护判定
                // 条件：距离目标还很远 (> ALLOW_ERROR)，但角速度极低 (< 0.3度/10ms)
                else if (fabs(target_angle - now_angle) > ALLOW_ERROR && fabs(derivative) < 0.3f) {
                    stall_counter++;
                    // 如果持续 150 个周期 (150 * 10ms = 1500ms) 依然不动，触发保护
                    if (stall_counter > 150) {
                        motor_set_speed(0);       // 强制切断动力
                        //motor_status_code = 3;    // 定义 3 为堵转异常状态
                        
                        // 打印报警
                        printf("{\"motor\":\"DC\", \"id\":%d, \"status\":\"stalled\", \"pos\":%.2f, \"msg\":\"Motor stalled! Protection triggered.\"}\n", MY_MOTOR_ID, now_angle);
                        
                        // 防止无限重复报警，将目标重置为当前位置
                        motor_status_code = 0; // 切回待机状态，等待下一次有效指令
                        target_angle = now_angle; 
                        ideal_angle = now_angle;
                        stall_counter = 0; // 重置堵转计数器
                    }
                }
                // 3. 绝对超时保护 (超过 6 秒还没到，将速度置为0 )
                else if (timeout_counter > cfg_timeout_s * 1000) {
                    motor_set_speed(0);       
                    motor_status_code = 0; // 退回待机，防止无限报警
                
                    printf("{\"motor\":\"DC\", \"id\":%d, \"status\":\"stalled\", \"pos\":%.2f, \"msg\":\"Motor stalled! Protection triggered.\"}\n", MY_MOTOR_ID, now_angle);
                
                    target_angle = now_angle; 
                    ideal_angle = now_angle;
                }
                // 4. 正常运行中
                else {
                    stall_counter = 0; // 只要电机还在正常转动，计数器就清零

                    float output = (Kp * error) + (Kd * derivative);

                    // 死区补偿
                    if (output > 0 && output < cfg_min_pwm) output = cfg_min_pwm;
                    else if (output < 0 && output > -cfg_min_pwm) output = -cfg_min_pwm;

                    // 限制最大输出
                    if (output > current_set_speed) output = current_set_speed;
                    if (output < -current_set_speed) output = -current_set_speed;

                    motor_set_speed((int)output);
                }
                
                previous_error = error;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(CONTROL_LOOP_MS));
        report_timer += CONTROL_LOOP_MS;

        if (led_blink_timer > 0) {
            led_blink_timer--;
            if (led_blink_timer == 0) led_strip_clear(led_strip); 
        }
        if (report_timer >= cfg_report_s * 1000) {
            const char* s_str = "standby";
            if (motor_status_code == 1) s_str = "running";
            else if (motor_status_code == 2) s_str = "arrived";
            else if (motor_status_code == 3) s_str = "stalled";
            
            // 定时上报当前状态和位置
            printf("{\"motor\":\"DC\", \"id\":%d, \"status\":\"%s\", \"pos\":%.2f}\n", 
                   MY_MOTOR_ID, s_str, now_angle);
            
            report_timer = 0;
        }
    }
}