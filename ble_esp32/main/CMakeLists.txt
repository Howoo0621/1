idf_component_register(
    SRCS
        "main.c"
        "hal/hal_can_esp32.c"
        "hal/hal_uart_esp32.c"
        "hal/hal_led_esp32.c"
        "hal/hal_strip_esp32.c"
        "hal/hal_button_esp32.c"
        "hal/hal_storage_esp32.c"
        "hal/hal_system_esp32.c"
        "hal/hal_ble_esp32.c"
        "app/config_mgr.c"
        "app/gateway.c"
        "app/enum_logic.c"
        "app/enum_manager.c"
        "app/ota.c"
        "app/ble_ota.c"
        "app/height_map.c"
        "app/indicator.c"
        "app/buttons.c"
        "app/lightshow.c"
        "app/mode_fsm.c"
        "app/motor_cmd.c"
        "app/ble_message.c"
    INCLUDE_DIRS
        "config"
        "hal"
        "app"
    REQUIRES
        # ESP-IDF 6.0 split the monolithic "driver" component: GPIO and UART
        # moved to dedicated components, while the legacy TWAI driver still
        # lives under "driver" (used by hal_can_esp32.c).
        driver               # legacy TWAI (driver/twai.h)
        esp_driver_gpio      # driver/gpio.h  (hal_button)
        esp_driver_uart      # driver/uart.h  (hal_uart)
        esp_hw_support       # esp_random.h   (enum collision tiebreak)
        app_update           # esp_ota_ops.h  (ble_ota.c)
        esp_partition        # esp_partition.h (ble_ota.c)
        nvs_flash
        bt
)

# The legacy TWAI driver is still fully functional in IDF 6.0 but emits a
# deprecation #warning. Keep the proven 50 kbit/s CAN code as-is and downgrade
# that warning from error so the build stays clean. Migrating to the new
# esp_twai.h node API is a future task tracked separately.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error=cpp)
