# Zig C toolchain. Requires `zig` on PATH and TINYFM_ZIG_TARGET
# (e.g. x86_64-linux-gnu, x86_64-windows-gnu).
#
# Wrappers exist because CMake invokes ar/ranlib like GNU binutils,
# while Zig exposes them as subcommands (`zig ar`, `zig ranlib`).

set(TINYFM_ZIG_TARGET "" CACHE STRING "Zig -target triple")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES TINYFM_ZIG_TARGET)
if(NOT TINYFM_ZIG_TARGET)
    message(FATAL_ERROR "Set TINYFM_ZIG_TARGET, e.g. -DTINYFM_ZIG_TARGET=x86_64-linux-gnu")
endif()


find_program(ZIG_EXECUTABLE NAMES zig REQUIRED)

get_filename_component(_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
if(CMAKE_HOST_WIN32)
    set(_ext ".cmd")
else()
    set(_ext "")
endif()

set(CMAKE_C_COMPILER "${_dir}/zig-cc${_ext}")
set(CMAKE_AR "${_dir}/zig-ar${_ext}")
set(CMAKE_RANLIB "${_dir}/zig-ranlib${_ext}")

if(TINYFM_ZIG_TARGET MATCHES "linux")
    set(CMAKE_SYSTEM_NAME Linux)
elseif(TINYFM_ZIG_TARGET MATCHES "windows")
    set(CMAKE_SYSTEM_NAME Windows)
else()
    message(FATAL_ERROR "Unsupported TINYFM_ZIG_TARGET=${TINYFM_ZIG_TARGET}")
endif()
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(CMAKE_C_FLAGS_INIT "-target ${TINYFM_ZIG_TARGET}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-target ${TINYFM_ZIG_TARGET}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT CMAKE_SYSTEM_NAME STREQUAL CMAKE_HOST_SYSTEM_NAME)
    set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
endif()
