# arm-none-eabi.toolchain.cmake
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR cortex-m0plus)

# Arm GNU Toolchain installed from Arm's tarball (the Ubuntu package lags
# behind, and C++20 modules need a recent GCC).  Falls back to the
# arm-none-eabi tools on PATH if the directory doesn't exist.
set(ARM_GNU_TOOLCHAIN_DIR "/opt/arm-gnu-toolchain-16.2.rel1-aarch64-arm-none-eabi"
    CACHE PATH "Arm GNU Toolchain installation directory")
if(EXISTS "${ARM_GNU_TOOLCHAIN_DIR}/bin/arm-none-eabi-g++")
    set(_tc_prefix "${ARM_GNU_TOOLCHAIN_DIR}/bin/")
else()
    set(_tc_prefix "")
endif()

set(CMAKE_C_COMPILER ${_tc_prefix}arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER ${_tc_prefix}arm-none-eabi-g++)

set(CMAKE_C_FLAGS "-mcpu=cortex-m0plus -mthumb -O2 -ffreestanding -fno-unwind-tables")
set(CMAKE_CXX_FLAGS "-mcpu=cortex-m0plus -mthumb -O2 -ffreestanding -fno-exceptions -fno-unwind-tables -fno-rtti")

set(CMAKE_EXE_LINKER_FLAGS "-nostartfiles -Wl,--gc-sections -Wl,--no-warn-rwx-segments")