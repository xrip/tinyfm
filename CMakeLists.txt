cmake_minimum_required(VERSION 3.20)
project(tinyfm LANGUAGES C)

add_executable(tinyfm
    src/main.c
    src/terminal.c
    src/zip.c
)

target_include_directories(tinyfm PRIVATE src)

if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR "tinyfm targets GCC with GNU C23 extensions")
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
    target_compile_options(tinyfm PRIVATE
        -Oz
        -ffunction-sections
        -fdata-sections
        -flto
        -fno-asynchronous-unwind-tables
        -fno-unwind-tables
        -fno-ident
        -fomit-frame-pointer
    )
    target_link_options(tinyfm PRIVATE
        -s
        -flto
        -Wl,--gc-sections
        -Wl,--build-id=none
        -Wl,-O1
    )
endif()

if(WIN32)
    target_link_libraries(tinyfm PRIVATE shell32)
endif()
