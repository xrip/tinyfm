cmake_minimum_required(VERSION 3.20)
project(tinyfm LANGUAGES C)

add_executable(tinyfm
    src/main.c
    src/terminal.c
    src/zip.c
)

target_include_directories(tinyfm PRIVATE src)

if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "tinyfm expects Zig's Clang C frontend")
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
# Zig 0.17-dev: -flto fails linking on Windows targets.
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    target_compile_options(tinyfm PRIVATE
        -Oz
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
    if(NOT WIN32)
        target_compile_options(tinyfm PRIVATE -flto)
        target_link_options(tinyfm PRIVATE -flto -Wl,--build-id=none)
    endif()
endif()

if(WIN32)
    target_link_libraries(tinyfm PRIVATE shell32)
endif()
