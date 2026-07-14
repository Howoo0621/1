cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "2.0.6")

# Use the checked-in managed component directly. This avoids running the
# component manager during every configure while keeping led_strip available.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/managed_components/espressif__led_strip")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(BLE_MAIN_CONTROLLER)
