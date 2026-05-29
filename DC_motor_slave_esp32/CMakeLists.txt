cmake_minimum_required(VERSION 3.16)

# 通过 -DMOTOR_ID=x 指定电机节点编号（2~5），必须显式指定
if(NOT DEFINED MOTOR_ID)
    message(FATAL_ERROR "MOTOR_ID not specified! Use: idf.py build -DMOTOR_ID=<2~6>")
endif()

# 将 MOTOR_ID 注入 C 编译器宏定义
add_compile_definitions(MOTOR_ID=${MOTOR_ID})
message(STATUS "Building for Motor ID: ${MOTOR_ID}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(dc_motor_gateway)
