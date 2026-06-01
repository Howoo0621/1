# CMake toolchain file for the GNU ARM Embedded (arm-none-eabi) compiler.
#
# Use with:
#   cmake -B build -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=../../cmake/arm-none-eabi.cmake \
#         -DCMAKE_BUILD_TYPE=RelWithDebInfo
#
# The toolchain binaries are expected to be on PATH (provided by the
# `apm32-dev` conda env or a Homebrew install of `gcc-arm-embedded`).

set(CMAKE_SYSTEM_NAME      Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

# Don't try to run produced binaries during compiler-id detection.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Allow override via -DARM_TOOLCHAIN_PREFIX=...; default resolves from PATH.
if(NOT DEFINED ARM_TOOLCHAIN_PREFIX)
    set(ARM_TOOLCHAIN_PREFIX "arm-none-eabi-")
endif()

find_program(ARM_GCC      ${ARM_TOOLCHAIN_PREFIX}gcc      REQUIRED)
find_program(ARM_GXX      ${ARM_TOOLCHAIN_PREFIX}g++      REQUIRED)
find_program(ARM_OBJCOPY  ${ARM_TOOLCHAIN_PREFIX}objcopy  REQUIRED)
find_program(ARM_OBJDUMP  ${ARM_TOOLCHAIN_PREFIX}objdump  REQUIRED)
find_program(ARM_SIZE     ${ARM_TOOLCHAIN_PREFIX}size     REQUIRED)
find_program(ARM_GDB      ${ARM_TOOLCHAIN_PREFIX}gdb)
find_program(ARM_AR       ${ARM_TOOLCHAIN_PREFIX}gcc-ar)
find_program(ARM_RANLIB   ${ARM_TOOLCHAIN_PREFIX}gcc-ranlib)

set(CMAKE_C_COMPILER   ${ARM_GCC})
set(CMAKE_CXX_COMPILER ${ARM_GXX})
set(CMAKE_ASM_COMPILER ${ARM_GCC})
set(CMAKE_AR           ${ARM_AR})
set(CMAKE_RANLIB       ${ARM_RANLIB})

# Cortex-M3 (APM32F103) – soft FPU, Thumb-only.
set(MCU_FLAGS "-mcpu=cortex-m3 -mthumb -mfloat-abi=soft")

# Common flags shared by C / C++ / ASM.
set(COMMON_FLAGS "${MCU_FLAGS} -ffunction-sections -fdata-sections -fno-common -Wall")

set(CMAKE_C_FLAGS_INIT       "${COMMON_FLAGS} -std=gnu11")
set(CMAKE_CXX_FLAGS_INIT     "${COMMON_FLAGS} -std=gnu++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics")
set(CMAKE_ASM_FLAGS_INIT     "${MCU_FLAGS} -x assembler-with-cpp")

# Newlib-nano keeps the image small; --specs=nosys.specs provides stub
# syscalls (_close/_read/_write/...). `--no-warn-rwx-segments` quiets a
# cosmetic warning about LOAD segments being RWX, normal on bare-metal
# Cortex-M binaries that don't use an MMU.
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "${MCU_FLAGS} --specs=nano.specs --specs=nosys.specs \
     -Wl,--gc-sections -Wl,--print-memory-usage \
     -Wl,--no-warn-rwx-segments")

# Per-config optimisation.
set(CMAKE_C_FLAGS_DEBUG_INIT          "-Og -g3")
set(CMAKE_C_FLAGS_RELEASE_INIT        "-O2 -DNDEBUG")
set(CMAKE_C_FLAGS_MINSIZEREL_INIT     "-Os -DNDEBUG")
set(CMAKE_C_FLAGS_RELWITHDEBINFO_INIT "-Og -g3 -DNDEBUG")
foreach(_lang CXX ASM)
    foreach(_cfg DEBUG RELEASE MINSIZEREL RELWITHDEBINFO)
        set(CMAKE_${_lang}_FLAGS_${_cfg}_INIT "${CMAKE_C_FLAGS_${_cfg}_INIT}")
    endforeach()
endforeach()

# Restrict find_xxx to the toolchain's sysroot.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
