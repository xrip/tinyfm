cmake_minimum_required(VERSION 3.20)
project(tinyfm LANGUAGES C)

add_executable(tinyfm
    src/main.c
    src/terminal.c
    src/zip.c
)

target_include_directories(tinyfm PRIVATE src)

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(tinyfm PRIVATE
        -std=gnu23
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
        -Wstrict-prototypes
    )
else()
    message(FATAL_ERROR "tinyfm targets GCC with GNU C23 extensions")
endif()

if(WIN32)
    target_link_libraries(tinyfm PRIVATE shell32)
endif()
