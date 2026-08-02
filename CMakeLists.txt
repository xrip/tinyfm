cmake_minimum_required(VERSION 3.20)
project(tinyfm LANGUAGES C)

set(TINYFM_PROFILE "desktop" CACHE STRING "Build profile: embedded or desktop")
set_property(CACHE TINYFM_PROFILE PROPERTY STRINGS embedded desktop)
if(TINYFM_PROFILE STREQUAL "embedded")
    set(TINYFM_EMBEDDED_PROFILE ON)
    set(TINYFM_DOS_FRAMEBUFFER ON)
    set(_tinyfm_optional_default OFF)
elseif(TINYFM_PROFILE STREQUAL "desktop")
    set(TINYFM_EMBEDDED_PROFILE OFF)
    set(TINYFM_DOS_FRAMEBUFFER OFF)
    set(_tinyfm_optional_default ON)
else()
    message(FATAL_ERROR "TINYFM_PROFILE must be embedded or desktop")
endif()

option(TINYFM_ZIP_SUPPORT "Open ZIP files as folders" ${_tinyfm_optional_default})
option(TINYFM_SHELL_SUPPORT "Run commands and open files with the host shell" ${_tinyfm_optional_default})
option(TINYFM_BUILD_TESTS "Build small host tests" OFF)

message(STATUS "tinyfm profile: ${TINYFM_PROFILE}; DOS framebuffer: ${TINYFM_DOS_FRAMEBUFFER}; ZIP: ${TINYFM_ZIP_SUPPORT}; shell: ${TINYFM_SHELL_SUPPORT}")

if(TINYFM_EMBEDDED_PROFILE)
    set(TINYFM_RAM_BYTES 32768 CACHE STRING "Total tinyfm RAM budget, including stack")
    set(TINYFM_STACK_BYTES 6144 CACHE STRING "Stack part of the RAM budget")
    set(TINYFM_ALLOCATOR_OVERHEAD_BYTES 64 CACHE STRING "Reserved allocator metadata")
    math(EXPR TINYFM_HEAP_BYTES
        "${TINYFM_RAM_BYTES} - ${TINYFM_STACK_BYTES} - ${TINYFM_ALLOCATOR_OVERHEAD_BYTES}")
    if(TINYFM_HEAP_BYTES LESS_EQUAL 0 OR TINYFM_RAM_BYTES GREATER 32768)
        message(FATAL_ERROR "tinyfm RAM settings must fit in 32768 bytes")
    endif()
endif()

set(TINYFM_SOURCES
    src/main.c
    src/terminal.c
    src/scratch.c
    src/textui.c
    src/fileio.c
    src/viewer.c
)
if(NOT TINYFM_EMBEDDED_PROFILE)
    list(APPEND TINYFM_SOURCES src/syntax.c)
endif()
if(TINYFM_ZIP_SUPPORT)
    list(APPEND TINYFM_SOURCES src/zip.c)
endif()
if(TINYFM_DOS_FRAMEBUFFER)
    list(APPEND TINYFM_SOURCES src/dosfb.c)
endif()

add_executable(tinyfm ${TINYFM_SOURCES})

function(tinyfm_apply_compile_options target)
    target_compile_options(${target} PRIVATE
        -std=gnu2x
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
        -Wstrict-prototypes
    )
endfunction()

function(tinyfm_apply_core_settings target)
    target_include_directories(${target} PRIVATE src)
    target_compile_definitions(${target} PRIVATE
        TINYFM_EMBEDDED_PROFILE=$<BOOL:${TINYFM_EMBEDDED_PROFILE}>
    )
    if(TINYFM_EMBEDDED_PROFILE)
        target_compile_definitions(${target} PRIVATE
            TINYFM_RAM_BYTES=${TINYFM_RAM_BYTES}
            TINYFM_STACK_BYTES=${TINYFM_STACK_BYTES}
            TINYFM_ALLOCATOR_OVERHEAD_BYTES=${TINYFM_ALLOCATOR_OVERHEAD_BYTES}
            TINYFM_HEAP_BYTES=${TINYFM_HEAP_BYTES}
        )
    endif()
    if(TINYFM_DOS_FRAMEBUFFER)
        target_compile_definitions(${target} PRIVATE TINYFM_DOS_FRAMEBUFFER=1)
    else()
        target_compile_definitions(${target} PRIVATE TINYFM_DOS_FRAMEBUFFER=0)
    endif()
    if(TINYFM_ZIP_SUPPORT)
        target_compile_definitions(${target} PRIVATE TINYFM_ZIP_SUPPORT=1)
    else()
        target_compile_definitions(${target} PRIVATE TINYFM_ZIP_SUPPORT=0)
    endif()
    if(TINYFM_SHELL_SUPPORT)
        target_compile_definitions(${target} PRIVATE TINYFM_SHELL_SUPPORT=1)
    else()
        target_compile_definitions(${target} PRIVATE TINYFM_SHELL_SUPPORT=0)
    endif()
    tinyfm_apply_compile_options(${target})
    target_compile_options(${target} PRIVATE -fstack-usage)
endfunction()

tinyfm_apply_core_settings(tinyfm)

# CLion/MinGW → GNU; Zig toolchain → Clang.
if(NOT CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$")
    message(FATAL_ERROR "tinyfm needs GCC or Zig/Clang with -std=gnu2x")
endif()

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

if(WIN32 AND TINYFM_SHELL_SUPPORT)
    target_link_libraries(tinyfm PRIVATE shell32)
endif()

if(TINYFM_BUILD_TESTS)
    enable_testing()
    add_executable(lifecycle_test
        tests/lifecycle_test.c
        ${TINYFM_SOURCES}
    )
    target_compile_definitions(lifecycle_test PRIVATE TINYFM_NO_MAIN=1)
    tinyfm_apply_core_settings(lifecycle_test)
    if(WIN32 AND TINYFM_SHELL_SUPPORT)
        target_link_libraries(lifecycle_test PRIVATE shell32)
    endif()
    add_test(NAME releases_app_memory COMMAND lifecycle_test)

    # copy_test.c includes main.c itself, so only link the support sources.
    set(_copy_test_sources
        tests/copy_test.c
        src/terminal.c
        src/scratch.c
        src/textui.c
        src/fileio.c
        src/viewer.c
    )
    if(TINYFM_ZIP_SUPPORT)
        list(APPEND _copy_test_sources src/zip.c)
    endif()
    if(TINYFM_DOS_FRAMEBUFFER)
        list(APPEND _copy_test_sources src/dosfb.c)
    endif()
    if(NOT TINYFM_EMBEDDED_PROFILE)
        list(APPEND _copy_test_sources src/syntax.c)
    endif()
    add_executable(copy_test ${_copy_test_sources})
    target_include_directories(copy_test PRIVATE src)
    target_compile_definitions(copy_test PRIVATE TINYFM_NO_MAIN=1)
    tinyfm_apply_core_settings(copy_test)
    if(WIN32 AND TINYFM_SHELL_SUPPORT)
        target_link_libraries(copy_test PRIVATE shell32)
    endif()
    add_test(NAME copy_move_delete
             COMMAND copy_test "${CMAKE_CURRENT_BINARY_DIR}")

    set(_viewer_search_test_sources
        tests/viewer_search_test.c
        src/viewer.c
        src/terminal.c
        src/scratch.c
        src/textui.c
        src/fileio.c
    )
    if(TINYFM_DOS_FRAMEBUFFER)
        list(APPEND _viewer_search_test_sources src/dosfb.c)
    endif()
    if(NOT TINYFM_EMBEDDED_PROFILE)
        list(APPEND _viewer_search_test_sources src/syntax.c)
    endif()
    add_executable(viewer_search_test ${_viewer_search_test_sources})
    target_include_directories(viewer_search_test PRIVATE src)
    tinyfm_apply_core_settings(viewer_search_test)
    add_test(NAME viewer_editor_search
             COMMAND viewer_search_test "${CMAKE_CURRENT_BINARY_DIR}")

    # The line editor is desktop-only, so its checks are too.
    if(NOT TINYFM_EMBEDDED_PROFILE)
        set(_editor_test_sources
            tests/editor_test.c
            src/viewer.c
            src/terminal.c
            src/scratch.c
            src/textui.c
            src/fileio.c
            src/syntax.c
        )
        if(TINYFM_DOS_FRAMEBUFFER)
            list(APPEND _editor_test_sources src/dosfb.c)
        endif()
        add_executable(editor_test ${_editor_test_sources})
        target_include_directories(editor_test PRIVATE src)
        tinyfm_apply_core_settings(editor_test)
        add_test(NAME editor_line_edits
                 COMMAND editor_test "${CMAKE_CURRENT_BINARY_DIR}")

        add_executable(syntax_test
            tests/syntax_test.c
            src/syntax.c
        )
        target_include_directories(syntax_test PRIVATE src)
        tinyfm_apply_core_settings(syntax_test)
        add_test(NAME syntax_highlighting COMMAND syntax_test)
    endif()

    if(TINYFM_ZIP_SUPPORT)
        file(ARCHIVE_CREATE
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/zip-test.zip"
            PATHS "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
            FORMAT zip
        )
        add_executable(zip_test
            tests/zip_test.c
            src/zip.c
            src/scratch.c
        )
        target_include_directories(zip_test PRIVATE src)
        target_compile_definitions(zip_test PRIVATE
            TINYFM_EMBEDDED_PROFILE=$<BOOL:${TINYFM_EMBEDDED_PROFILE}>
        )
        tinyfm_apply_compile_options(zip_test)
        add_test(NAME zip_bounded_scratch
                 COMMAND zip_test "${CMAKE_CURRENT_BINARY_DIR}/zip-test.zip")
    endif()
endif()
