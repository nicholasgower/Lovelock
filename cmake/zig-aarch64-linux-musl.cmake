# Cross build for ARM64 Linux with Zig: a static, headless (no SDL2) program.
# Set ZIG to the compiler path, or have zig on PATH.  See docs/ARM64.md.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

if(NOT ZIG)
    if(DEFINED ENV{ZIG})
        set(ZIG "$ENV{ZIG}")
    else()
        find_program(ZIG zig REQUIRED)
    endif()
endif()
file(TO_CMAKE_PATH "${ZIG}" ZIG)
set(ZIG "${ZIG}" CACHE FILEPATH "Zig compiler")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ZIG)

set(CMAKE_C_COMPILER "${ZIG}" cc -target aarch64-linux-musl)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
