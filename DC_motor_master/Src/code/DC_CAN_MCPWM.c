// NeoPixel 绿灯测试代码
#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/mcpwm_prelude.h"
#include "driver/twai.h" // ESP32 CAN 驱动
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include <string.h>
#include "driver/gpio.h" // 新增：GPIO 控制库
#include "led_strip.h"   // 引入 WS2812 幻彩灯驱动库


static const char *TAG = "CAN_MOTOR_CTRL";

// --- 节点标识 ---
#define MY_MOTOR_ID       0x05 // 直流电机 ID

// --- 引脚定义 ---
#define MOTOR_PIN_A       15
#define MOTOR_PIN_B       16
#define ADC_CHAN          ADC_CHANNEL_6 // GPIO 7
#define CAN_TX_PIN        5             // 根据实际接线修改
#define CAN_RX_PIN        4             // 根据实际接线修改
#define LED_GREEN_PIN     48            // WS2812 幻彩灯引脚 (ESP32-S3 板载)
//#define MIN_PWM           4500          // 设置最小有效 PWM 

// --- 硬件参数 ---
#define V_MIN             0.0f
#define V_MAX             3137.0f       // 最大有效电压
#define ANGLE_AT_VMAX     340.0f        // 最大电压时的物理角度
#define ALLOW_ERROR       1.5f          // 容差范围(度)
#define CONTROL_LOOP_MS   10            // 控制环周期(10ms)

// --- PWM 配置 ---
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

// --- 全局变量 ---
adc_oneshot_unit_handle_t adc1_handle;
adc_cali_handle_t adc_cali_handle = NULL;

// 定义 WS2812 全局句柄
led_strip_handle_t led_strip;

// 控制参数
float Kp = 500.0f;         // 比例系数
float Kd = 50.0f;          // 微分系数
float previous_error = 0.0f;
// --- 新增：绝对超时保护变量 ---
#define MAX_MOTION_TIME_MS 6000 // 最大允许运动时间：6000毫秒 (6秒)
uint32_t timeout_counter = 0;   // 超时计数器

// 运行状态变量
uint8_t current_sub_mode = 1;      // 0:速度, 1:常规位置, 2:时间约束位置
float target_angle = 0.0f;         // 最终目标角度
float ideal_angle = 0.0f;          // 时间约束模式下的插补(虚拟)目标角度
int16_t current_set_speed = 0;     // 目标速度 或 最大限速 (-10000 ~ 10000)
int16_t actual_pwm_output = 0;     // 当前实际输出的PWM
uint16_t stall_counter = 0;        // 堵转检测计数器
int current_min_pwm = 4500;        // 当前死区补偿最小PWM，设置默认4500
int current_timeout_ms = 6000;     // 当前超时保护时间， 默认 6000ms
int current_report_ms = 1000;      // 当前汇报率， 默认 1000ms

// 时间约束模式专用变量
float start_angle = 0.0f;
uint16_t expected_time_ms = 0;
uint16_t elapsed_time_ms = 0;

// 电机状态码
uint8_t motor_status_code = 0; // 000:待机, 001:运行, 010:到位

// --- 函数声明 ---
void motor_set_speed(int speed);
float get_current_angle();
void send_feedback_frame(uint8_t base_mode, uint8_t status_code);

// --- 硬件初始化 ---
void hardware_init() {
    // 1. PWM 初始化
    // ==========================================
    // 1. 初始化 MCPWM 定时器 (设定频率 5kHz)
    // ==========================================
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

    // 2. ADC 初始化
    adc_oneshot_unit_init_cfg_t adc_cfg = { .unit_id = ADC_UNIT_1 };
    adc_oneshot_new_unit(&adc_cfg, &adc1_handle);
    adc_oneshot_chan_cfg_t chan_cfg = { .bitwidth = ADC_BITWIDTH_DEFAULT, .atten = ADC_ATTEN_DB_11 };
    adc_oneshot_config_channel(adc1_handle, ADC_CHAN, &chan_cfg);

    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHAN, .atten = ADC_ATTEN_DB_11, .bitwidth = ADC_BITWIDTH_DEFAULT
    };
    adc_cali_create_scheme_curve_fitting(&cali_cfg, &adc_cali_handle);

    // 3. CAN(TWAI) 初始化
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX_PIN, CAN_RX_PIN, TWAI_MODE_NORMAL);
    // ==========================================
    // 手动覆盖默认的队列长度
    // ==========================================
    g_config.rx_queue_len = 50;  // 将接收队列容量扩大到 50（默认是 5）
    g_config.tx_queue_len = 20;  // 建议将发送队列也适当扩大（默认是 5）
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_50KBITS(); // 设置波特率50Kbps
    
    // 硬件过滤器：只接收发给本机ID的帧 (简单配置，可根据需求加强)
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL(); 

    if (twai_driver_install(&g_config, &t_config, &f_config) == ESP_OK) {
        twai_start();
        ESP_LOGI(TAG, "CAN(TWAI) Driver installed and started.");
    } else {
        ESP_LOGE(TAG, "Failed to initialize CAN(TWAI).");
    }

    // 4：WS2812 幻彩指示灯初始化
    led_strip_config_t strip_config = {
        .strip_gpio_num = LED_GREEN_PIN,
        .max_leds = 1,
    };
    led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000, // 10MHz 分辨率
        .flags.with_dma = false,
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_config, &rmt_config, &led_strip));
     
    // 初始化时确保灯是熄灭的
    led_strip_clear(led_strip); 

}

// 设置电机速度
void motor_set_speed(int speed) {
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

// 获取当前平滑角度
float get_current_angle() {
    int raw, mv;
    adc_oneshot_read(adc1_handle, ADC_CHAN, &raw);
    adc_cali_raw_to_voltage(adc_cali_handle, raw, &mv);
    
    float angle = ((float)mv - V_MIN) / (V_MAX - V_MIN) * ANGLE_AT_VMAX;
    if (angle < 0) angle = 0;
    if (angle > ANGLE_AT_VMAX) angle = ANGLE_AT_VMAX;
    return angle;
}

// --- 发送反馈帧 ---
void send_feedback_frame(uint8_t base_mode, uint8_t status_code) {
    twai_message_t tx_msg;
    tx_msg.extd = 0; // 标准帧
    tx_msg.rtr = 0;  // 数据帧
    tx_msg.identifier = MY_MOTOR_ID; // Bit 10~8=000, Bit 7~0=ID
    tx_msg.data_length_code = 8;

    // Byte 0: 状态与确认 [7:5]状态码 | [4]保留0 | [3:2]子模式 | [1:0]指令
    tx_msg.data[0] = (status_code << 5) | ((current_sub_mode & 0x03) << 2) | (base_mode & 0x03);
    
    // Byte 1: 电流 (暂无硬件支持，填0)
    tx_msg.data[1] = 0;
     
    // Byte 2~3: 实际位置 0~65535 映射 0~360
    uint16_t pos_raw = (uint16_t)((get_current_angle() / 360.0f) * 65535.0f);
    tx_msg.data[2] = (pos_raw >> 8) & 0xFF;
    tx_msg.data[3] = pos_raw & 0xFF;
    
    // Byte 4~5: 实际速度/PWM
    tx_msg.data[4] = (actual_pwm_output >> 8) & 0xFF;
    tx_msg.data[5] = actual_pwm_output & 0xFF;
    
    // Byte 6: 温度 (暂无，填0)
    tx_msg.data[6] = 0;
    
    // Byte 7: 电压 (暂无，填0)
    tx_msg.data[7] = 0;

    twai_transmit(&tx_msg, pdMS_TO_TICKS(10));
}

// --- 主循环 ---
void app_main(void) {
    vTaskDelay(pdMS_TO_TICKS(MY_MOTOR_ID * 10)); // 启动时错开 10ms * ID 的延时，避免多个电机同时启动时的总线冲突
    hardware_init();
    motor_set_speed(0);

    ESP_LOGI(TAG, "CAN Motor Controller Started. Motor ID: %d", MY_MOTOR_ID);

    uint32_t report_timer = 0;
    uint8_t led_blink_timer = 0; // 用于控制绿灯亮起的持续时间

    while (1) {
        // =========================================================
        // 【修复 1】：添加 CAN Bus-Off 软件级断连自动恢复逻辑
        // =========================================================
        twai_status_info_t status_info;
        if (twai_get_status_info(&status_info) == ESP_OK) {
            if (status_info.state == TWAI_STATE_BUS_OFF) {
                ESP_LOGE(TAG, "CAN 发生严重总线错误 (Bus-Off)！正在尝试硬件恢复...");
                twai_initiate_recovery(); // 触发恢复流程
            } else if (status_info.state == TWAI_STATE_STOPPED) {
                ESP_LOGI(TAG, "CAN 恢复完成，正在重新启动总线...");
                twai_start(); // 恢复完毕后重新挂载到总线
            }
        }

        // =========================================================
        // 【修复 2】：使用 while 循环一次性排空 RX 队列，防止并发丢包
        // =========================================================
        twai_message_t rx_msg;
        while (twai_receive(&rx_msg, 0) == ESP_OK) {
            
            // 过滤出主控(ID:0x000)发来的帧
            if (rx_msg.identifier == 0x000) {

                // 收到指令，点亮 WS2812 为绿色 
                led_strip_set_pixel(led_strip, 0, 0, 150, 0); 
                led_strip_refresh(led_strip); 
                led_blink_timer = 5;

                // 过滤：仅处理发给本机或广播的报文
                if (rx_msg.data[1] == MY_MOTOR_ID || rx_msg.data[1] == 0x00) {
                    uint8_t base_mode = rx_msg.data[0] & 0x03;
                    uint8_t sub_mode = (rx_msg.data[0] >> 2) & 0x07;

                    if (base_mode == 0x00) {
                        // 查询帧：立即回传
                        send_feedback_frame(0x00, motor_status_code);
                    } 
                    else if (base_mode == 0x03) {
                        // 急停帧
                        motor_set_speed(0);
                        current_sub_mode = 0;
                        current_set_speed = 0;
                        motor_status_code = 0; // 待机
                        ESP_LOGW(TAG, "EMERGENCY STOP!");
                        send_feedback_frame(0x03, motor_status_code);
                    }
                    else if (base_mode == 0x01) {
                        // 控制帧
                        current_sub_mode = sub_mode;
                        motor_status_code = 1; // 运行中

                        uint16_t pos_raw = (rx_msg.data[2] << 8) | rx_msg.data[3];
                        target_angle = ((float)pos_raw / 65535.0f) * 360.0f;

                        int16_t val_raw = (rx_msg.data[4] << 8) | rx_msg.data[5];

                        // =========================================================
                        // 【修复 3】：接收新目标时，立刻重置微分误差，防止产生暴力 PWM 尖峰
                        // =========================================================
                        previous_error = target_angle - get_current_angle();
                        stall_counter = 0; // 同时重置堵转计数器，给新目标一个干净的开始
                        timeout_counter = 0; // 收到新指令，重置超时倒计时！

                        if (sub_mode == 0) {
                            // 速度模式
                            current_set_speed = val_raw;
                            motor_set_speed(current_set_speed);
                        } 
                        else if (sub_mode == 1) {
                            // 常规位置模式
                            current_set_speed = val_raw; 
                            ideal_angle = target_angle;  
                        }
                        else if (sub_mode == 2) {
                            // 时间约束模式
                            start_angle = get_current_angle();
                            ideal_angle = start_angle;
                            expected_time_ms = val_raw;  
                            elapsed_time_ms = 0;
                            current_set_speed = 10000;   
                        }
                    }
                    // ==========================================
                    // 解析配置帧 (Base Mode == 2)
                    // ==========================================
                    else if (base_mode == 0x02) {
                        uint16_t new_pwm = (rx_msg.data[2] << 8) | rx_msg.data[3];
                        if (new_pwm > 0 && new_pwm <= 10000) {
                        current_min_pwm = new_pwm; // 更新本地死区变量
                        // printf("Updated min PWM to %d\n", current_min_pwm); // 调试用
                        }
                        // 解析超时 (Byte 6) 和 汇报率 (Byte 7)，单位转为 ms
                        if (rx_msg.data[6] > 0) {
                            current_timeout_ms = rx_msg.data[6] * 1000;
                        }
                        if (rx_msg.data[7] > 0) {
                            current_report_ms = rx_msg.data[7] * 1000;
                        }
                    }
                }
            }
        } // 结束 while 接收循环

        // 2. 获取当前状态用于闭环
        float now_angle = get_current_angle();

        // 3. 按照 10ms 周期执行运动控制逻辑
        if (motor_status_code == 1) { 
            
            if (current_sub_mode == 1 || current_sub_mode == 2) {
                // --- 时间约束插补算法 ---
                if (current_sub_mode == 2) {
                    elapsed_time_ms += CONTROL_LOOP_MS;
                    if (elapsed_time_ms < expected_time_ms && expected_time_ms > 0) {
                        ideal_angle = start_angle + (target_angle - start_angle) * ((float)elapsed_time_ms / expected_time_ms);
                    } else {
                        ideal_angle = target_angle; 
                    }
                }
                timeout_counter += CONTROL_LOOP_MS; // 每次循环增加 10ms
                // --- PD 位置环核心 ---
                float error = ideal_angle - now_angle;            
                float derivative = error - previous_error;          

                // 1. 正常到位判定
                if (fabs(target_angle - now_angle) <= ALLOW_ERROR && fabs(derivative) < 0.1f && ideal_angle == target_angle) {
                    motor_set_speed(0);
                    motor_status_code = 2; // 到位
                    stall_counter = 0;     // 清零堵转计数
                    //  到位后主动上报一次，通知网关
                    send_feedback_frame(0x00, motor_status_code);
                } 
                // 2. 堵转保护判定
                // 条件：距离目标还很远 (> ALLOW_ERROR)，但角速度极低 (< 0.3度/10ms)
                else if (fabs(target_angle - now_angle) > ALLOW_ERROR && fabs(derivative) < 0.3f) {
                    stall_counter++;
                    // 如果持续 150 个周期 (150 * 10ms = 1500ms) 依然一动不动，触发保护
                    if (stall_counter > 150) {
                        motor_set_speed(0);       // 强制切断动力
                        //motor_status_code = 3;    // 定义 3 为堵转异常状态
                        
                        // 打印报警
                        send_feedback_frame(0x00, 3); // 通过状态码 3 上报堵转异常
                        
                        // 防止无限重复报警，将目标重置为当前位置
                        motor_status_code = 0; // 回到待机状态，等待新指令
                        target_angle = now_angle; 
                        ideal_angle = now_angle;
                        stall_counter = 0; // 清零计数器，给新目标一个干净的开始
                    }
                }
                // 3. 绝对超时保护判定
                else if (timeout_counter > current_timeout_ms) {
                    motor_set_speed(0);       
                    motor_status_code = 0; // 退回待机，防止无限报警
                
                    send_feedback_frame(0x00, 3); // 往总线发堵转状态码 3
                
                    target_angle = now_angle; 
                    ideal_angle = now_angle;
                }
                // 4. 正常运行中
                else {
                    stall_counter = 0; // 只要电机还在正常转动，计数器就清零

                    float output = (Kp * error) + (Kd * derivative);

                    // 死区补偿
                    if (output > 0 && output < current_min_pwm) output = current_min_pwm;
                    else if (output < 0 && output > -current_min_pwm) output = -current_min_pwm;

                    // 限制最大输出
                    if (output > current_set_speed) output = current_set_speed;
                    if (output < -current_set_speed) output = -current_set_speed;

                    motor_set_speed((int)output);
                }
                
                previous_error = error;
            }
        }

        // 4. 控制循环节拍
        vTaskDelay(pdMS_TO_TICKS(CONTROL_LOOP_MS));
        report_timer += CONTROL_LOOP_MS;

        // 处理 WS2812 绿灯熄灭逻辑
        if (led_blink_timer > 0) {
            led_blink_timer--;
            if (led_blink_timer == 0) {
                led_strip_clear(led_strip); 
            }
        }

        // 定期主动上报逻辑 
        if (report_timer >= current_report_ms) {
            send_feedback_frame(0x00, motor_status_code);
            report_timer = 0;
        }
    }
}