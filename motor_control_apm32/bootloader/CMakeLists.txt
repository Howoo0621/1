# CAN bootloader for the APM32F103CB slave (first 16 KB of flash).
#
# Configure (from repo root, after `conda activate apm32-dev`):
#   cmake -S motor_control_apm32/bootloader \
#         -B motor_control_apm32/bootloader/build-gcc \
#         -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake \
#         -DCMAKE_BUILD_TYPE=MinSizeRel
#   cmake --build motor_control_apm32/bootloader/build-gcc

cmake_minimum_required(VERSION 3.22)

if(NOT CMAKE_TOOLCHAIN_FILE AND NOT CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR
        "Pass -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/arm-none-eabi.cmake to configure this project.")
endif()

project(dc_motor_bootloader C ASM)

set(APP_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/../app")
set(COMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../common")
set(GCC_DIR    "${APP_DIR}/Libraries/Device/Geehy/APM32F10x/Source/gcc")

set(DEVICE_DEFINE "APM32F103xB")
set(LINKER_SCRIPT "${GCC_DIR}/apm32f103xb_boot.ld")
set(STARTUP_FILE  "${GCC_DIR}/startup_apm32f103xb.S")
set(HSE_VALUE     "8000000U")

# Only the SPL drivers the bootloader actually pulls in survive --gc-sections.
file(GLOB SPL_SOURCES CONFIGURE_DEPENDS
     "${APP_DIR}/Libraries/APM32F10x_StdPeriphDriver/src/*.c")

set(ELF_TARGET ${PROJECT_NAME}.elf)

add_executable(${ELF_TARGET}
    ${CMAKE_CURRENT_SOURCE_DIR}/bl_main.c
    ${COMMON_DIR}/ota_protocol.c
    ${APP_DIR}/Source/board_driver.c
    ${APP_DIR}/Source/system_apm32f10x.c
    ${APP_DIR}/Source/node_id_storage.c
    ${APP_DIR}/Source/crc32.c
    ${SPL_SOURCES}
    ${STARTUP_FILE}
)

target_include_directories(${ELF_TARGET} PRIVATE
    ${APP_DIR}/Include
    ${COMMON_DIR}
    ${APP_DIR}/Libraries/APM32F10x_StdPeriphDriver/inc
    ${APP_DIR}/Libraries/CMSIS/Include
    ${APP_DIR}/Libraries/Device/Geehy/APM32F10x/Include
)

target_compile_definitions(${ELF_TARGET} PRIVATE
    ${DEVICE_DEFINE}
    USE_STDPERIPH_DRIVER
    HSE_VALUE=${HSE_VALUE}
)

set_source_files_properties(${SPL_SOURCES} PROPERTIES COMPILE_FLAGS "-w")

target_link_options(${ELF_TARGET} PRIVATE
    -T${LINKER_SCRIPT}
    -Wl,-Map=${PROJECT_NAME}.map,--cref
)
set_target_properties(${ELF_TARGET} PROPERTIES LINK_DEPENDS ${LINKER_SCRIPT})

add_custom_command(TARGET ${ELF_TARGET} POST_BUILD
    COMMAND ${ARM_OBJCOPY} -O ihex   $<TARGET_FILE:${ELF_TARGET}> ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.hex
    COMMAND ${ARM_OBJCOPY} -O binary $<TARGET_FILE:${ELF_TARGET}> ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.bin
    COMMAND ${ARM_SIZE} --format=berkeley $<TARGET_FILE:${ELF_TARGET}>
    BYPRODUCTS ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.hex ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.bin
    COMMENT "Generating ${PROJECT_NAME}.hex / .bin and reporting size"
)
