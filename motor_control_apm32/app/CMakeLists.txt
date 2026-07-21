# Top-level CMake build for the APM32F103CB slave firmware.
#
# Configure (from repo root, after `conda activate apm32-dev`):
#   cmake -S motor_control_apm32/app \
#         -B motor_control_apm32/app/build-gcc \
#         -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake \
#         -DCMAKE_BUILD_TYPE=RelWithDebInfo
#   cmake --build motor_control_apm32/app/build-gcc
#
# Flash / debug helpers (require OpenOCD on PATH):
#   cmake --build .../build-gcc --target flash
#   cmake --build .../build-gcc --target erase
#   cmake --build .../build-gcc --target gdb     # interactive GDB session

cmake_minimum_required(VERSION 3.22)

# Reject in-tree configures of the host compiler (catches users who forget
# -DCMAKE_TOOLCHAIN_FILE=...).
if(NOT CMAKE_TOOLCHAIN_FILE AND NOT CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR
        "Pass -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/arm-none-eabi.cmake to configure this project.")
endif()

project(motor_control_apm32 C ASM)

# -----------------------------------------------------------------------------
# Target device (APM32F103CB: 128 KB flash, 20 KB RAM, Cortex-M3 @ 72 MHz max).
# -----------------------------------------------------------------------------
set(DEVICE_DEFINE  "APM32F103xB"   CACHE STRING "Geehy device macro")

# When ON (default) the application is linked at 0x08004000 to run behind the
# 16 KB CAN bootloader (motor_control_apm32/bootloader), sets SCB->VTOR, and
# accepts the reboot-into-bootloader CAN command. Set OFF for a standalone
# image at 0x08000000 (no firmware-over-CAN; flash the whole chip directly).
option(WITH_BOOTLOADER "Link the app to run behind the CAN bootloader (0x08004000)" ON)
if(WITH_BOOTLOADER)
    set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Device/Geehy/APM32F10x/Source/gcc/apm32f103xb_app.ld")
else()
    set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Device/Geehy/APM32F10x/Source/gcc/apm32f103xb_flash.ld")
endif()
set(STARTUP_FILE   "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Device/Geehy/APM32F10x/Source/gcc/startup_apm32f103xb.S"
    CACHE FILEPATH "Startup assembly file")
set(HSE_VALUE      "8000000U" CACHE STRING "External oscillator frequency in Hz")

option(BUILD_TEST_FIRMWARE "Compile the UART1 debug shell for HIL testing" OFF)
option(MT6701_DIAG "Build the sensor bring-up diagnostic (replaces the control loop)" OFF)
option(SENSOR_KTH5502 "Use the KTH5502 I2C command-frame angle sensor" OFF)
option(MT6701 "Use the MT6701 angle sensor" ON)
option(HALLER_TEST "Stream Hall sensor CSV diagnostics" OFF)
option(VOFA_STREAM "In sensor diagnostic mode, stream plain CSV values for VOFA" OFF)
option(CAN_RAW_ECHO_DEBUG "Send a periodic raw CAN debug frame: ID 0x000 DLC 1 DATA 0x05 (bench debug only)" OFF)
set(APM32_APP_VERSION_MAJOR "1" CACHE STRING "APM32 application firmware major version")
set(APM32_APP_VERSION_MINOR "0" CACHE STRING "APM32 application firmware minor version")
set(APM32_APP_VERSION_PATCH "0" CACHE STRING "APM32 application firmware patch version")

if(SENSOR_KTH5502 AND MT6701)
    message(FATAL_ERROR "Select exactly one sensor driver: SENSOR_KTH5502 or MT6701, not both")
endif()
if(NOT SENSOR_KTH5502 AND NOT MT6701)
    message(FATAL_ERROR "Select exactly one sensor driver: SENSOR_KTH5502 or MT6701")
endif()

if(NOT EXISTS "${LINKER_SCRIPT}")
    message(FATAL_ERROR "Linker script not found: ${LINKER_SCRIPT}")
endif()
if(NOT EXISTS "${STARTUP_FILE}")
    message(FATAL_ERROR "Startup file not found: ${STARTUP_FILE}")
endif()

# -----------------------------------------------------------------------------
# Sources
# -----------------------------------------------------------------------------
file(GLOB APP_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Source/*.c")
file(GLOB SPL_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/APM32F10x_StdPeriphDriver/src/*.c")

# Shared OTA receive state machine. Used by the app only behind the bootloader
# (bootloader_update.c, CONFIG 0xB2 → flash the boot region); --gc-sections
# drops it from a standalone WITH_BOOTLOADER=OFF image where nothing calls it.
set(COMMON_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../common/ota_protocol.c")

set(ELF_TARGET ${PROJECT_NAME}.elf)

add_executable(${ELF_TARGET}
    ${APP_SOURCES}
    ${COMMON_SOURCES}
    ${SPL_SOURCES}
    ${STARTUP_FILE}
)

target_include_directories(${ELF_TARGET} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/../common
    ${CMAKE_CURRENT_SOURCE_DIR}/Libraries/APM32F10x_StdPeriphDriver/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/Libraries/CMSIS/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Device/Geehy/APM32F10x/Include
)

target_compile_definitions(${ELF_TARGET} PRIVATE
    ${DEVICE_DEFINE}
    USE_STDPERIPH_DRIVER
    HSE_VALUE=${HSE_VALUE}
    APM32_APP_VERSION_MAJOR=${APM32_APP_VERSION_MAJOR}
    APM32_APP_VERSION_MINOR=${APM32_APP_VERSION_MINOR}
    APM32_APP_VERSION_PATCH=${APM32_APP_VERSION_PATCH}
    $<$<BOOL:${BUILD_TEST_FIRMWARE}>:TEST_BUILD>
    $<$<BOOL:${WITH_BOOTLOADER}>:WITH_BOOTLOADER>
    $<$<BOOL:${MT6701_DIAG}>:MT6701_DIAG>
    $<$<BOOL:${SENSOR_KTH5502}>:SENSOR_KTH5502>
    $<$<BOOL:${MT6701}>:MT6701>
    $<$<BOOL:${HALLER_TEST}>:HALLER_TEST>
    $<$<BOOL:${VOFA_STREAM}>:VOFA_STREAM>
    $<$<BOOL:${CAN_RAW_ECHO_DEBUG}>:CAN_RAW_ECHO_DEBUG>
)

if(BUILD_TEST_FIRMWARE)
    message(STATUS "BUILD_TEST_FIRMWARE=ON — linking UART debug shell")
endif()
if(CAN_RAW_ECHO_DEBUG)
    message(STATUS "CAN_RAW_ECHO_DEBUG=ON - bench-only periodic raw CAN debug TX enabled")
endif()
# test_shell.c is glob-picked from Source/*.c. When BUILD_TEST_FIRMWARE=OFF
# the whole file is wrapped in `#ifdef TEST_BUILD` and compiles to an
# empty translation unit, so it costs nothing in production builds.

# Disable warnings inside vendor library to keep the app build clean.
set_source_files_properties(${SPL_SOURCES} PROPERTIES COMPILE_FLAGS "-w")

target_link_options(${ELF_TARGET} PRIVATE
    -T${LINKER_SCRIPT}
    -Wl,-Map=${PROJECT_NAME}.map,--cref
)
set_target_properties(${ELF_TARGET} PROPERTIES LINK_DEPENDS ${LINKER_SCRIPT})

# -----------------------------------------------------------------------------
# Post-build: produce .hex / .bin and print size summary.
# -----------------------------------------------------------------------------
set(HEX_FILE ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.hex)
set(BIN_FILE ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.bin)

add_custom_command(TARGET ${ELF_TARGET} POST_BUILD
    COMMAND ${ARM_OBJCOPY} -O ihex   $<TARGET_FILE:${ELF_TARGET}> ${HEX_FILE}
    COMMAND ${ARM_OBJCOPY} -O binary $<TARGET_FILE:${ELF_TARGET}> ${BIN_FILE}
    COMMAND ${ARM_SIZE} --format=berkeley $<TARGET_FILE:${ELF_TARGET}>
    BYPRODUCTS ${HEX_FILE} ${BIN_FILE}
    COMMENT "Generating ${PROJECT_NAME}.hex / .bin and reporting size"
)

# -----------------------------------------------------------------------------
# OpenOCD targets (host tooling).
# -----------------------------------------------------------------------------
set(OPENOCD_CFG "${CMAKE_SOURCE_DIR}/../openocd/apm32f103cb.cfg" CACHE FILEPATH "OpenOCD board config")
find_program(OPENOCD_BIN openocd)

if(OPENOCD_BIN)
    add_custom_target(flash
        COMMAND ${OPENOCD_BIN} -f ${OPENOCD_CFG}
                -c "program ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.elf verify reset exit"
        DEPENDS ${ELF_TARGET}
        USES_TERMINAL
        COMMENT "Flashing ${PROJECT_NAME}.elf via OpenOCD")

    add_custom_target(erase
        COMMAND ${OPENOCD_BIN} -f ${OPENOCD_CFG}
                -c "init" -c "reset halt" -c "stm32f1x mass_erase 0" -c "exit"
        USES_TERMINAL
        COMMENT "Mass-erasing internal flash")

    add_custom_target(reset
        COMMAND ${OPENOCD_BIN} -f ${OPENOCD_CFG} -c "init" -c "reset run" -c "exit"
        USES_TERMINAL
        COMMENT "Resetting target")

    if(ARM_GDB)
        add_custom_target(gdb
            COMMAND ${ARM_GDB}
                -ex "target extended-remote | ${OPENOCD_BIN} -f ${OPENOCD_CFG} -c \"gdb_port pipe; log_output openocd.log\""
                -ex "monitor reset halt"
                -ex "load"
                -ex "monitor reset halt"
                $<TARGET_FILE:${ELF_TARGET}>
            DEPENDS ${ELF_TARGET}
            USES_TERMINAL
            COMMENT "Launching arm-none-eabi-gdb (pipe to openocd)")
    endif()
else()
    message(STATUS "openocd not found on PATH; flash/erase/reset/gdb targets disabled")
endif()
