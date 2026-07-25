cmake_minimum_required(VERSION 3.20)
project(tinyfm LANGUAGES C)

add_executable(tinyfm
    src/main.c
    src/terminal.c
    src/zip.c
)

target_include_directories(tinyfm PRIVATE src)

# CLion/MinGW → GNU; Zig toolchain → Clang.
if(NOT CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$")
    message(FATAL_ERROR "tinyfm needs GCC or Zig/Clang with -std=gnu23")
endif()

target_compile_options(tinyfm PRIVATE
    -std=gnu23
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wshadow
    -Wstrict-prototypes
)

# Size-focused Release / MinSizeRel (Debug keeps -g from the toolchain defaults).
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(tinyfm PRIVATE -Os)
    else()
        target_compile_options(tinyfm PRIVATE -Oz)
    endif()

    target_compile_options(tinyfm PRIVATE
        -ffunction-sections
        -fdata-sections
        -fno-asynchronous-unwind-tables
        -fno-unwind-tables
        -fno-ident
        -fomit-frame-pointer
    )
    target_link_options(tinyfm PRIVATE
        -s
        -Wl,--gc-sections
    )

    # Zig 0.17-dev: -flto fails on windows-gnu (zigc bitcode). MinGW GCC LTO is fine.
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU" OR NOT WIN32)
        target_compile_options(tinyfm PRIVATE -flto)
        target_link_options(tinyfm PRIVATE -flto)
    endif()
    if(NOT WIN32)
        target_link_options(tinyfm PRIVATE -Wl,--build-id=none)
    endif()
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_link_options(tinyfm PRIVATE -Wl,-O1)
    endif()
endif()

if(WIN32)
    target_link_libraries(tinyfm PRIVATE shell32)
endif()
