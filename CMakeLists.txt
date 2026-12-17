# =============================================================================
# SimEarthRecomp - CMakeLists.txt
#
# 16-bit DOS static recompilation project built with pcrecomp. The host is a
# native executable (MSVC or gcc/clang) that runs lifted 16-bit code against
# the runtime/recomp16 DOS compatibility layer (vendored under src/recomp/).
# =============================================================================

cmake_minimum_required(VERSION 3.20)

project(SimEarthRecomp VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)

# pcrecomp checkout used for pcrecomp_gen.cmake and (at lift time) tools/.
if(NOT DEFINED PCRECOMP)
    set(PCRECOMP "C:/Users/steph/Documents/pcrecomp" CACHE PATH "pcrecomp checkout")
endif()

# =============================================================================
# Compiler settings
# =============================================================================

if(MSVC)
    # Lifted call graphs can be deep; keep a generous native stack.
    add_link_options(/STACK:8388608)

    # Generated code is added by pcrecomp_gen_sources() with /w; keep the
    # hand-written runtime readable without drowning in conversion warnings.
    add_compile_options(/W1)
    add_compile_options(/wd4996)
    add_compile_options(/wd4244)
    add_compile_options(/wd4146)
    add_compile_options(/wd4102)
    add_compile_options(/wd4013)
    add_compile_options(/wd4101)
    add_compile_options(/wd4267)
    add_compile_options(/wd4018)
endif()

# =============================================================================
# Sources
# =============================================================================

# Hand-written host + DOS runtime. src/recomp/ is vendored from
# pcrecomp/runtime/recomp16 (with Civ-specific startup.c / recomp_trace.c
# left out); SimEarth adaptations belong here.
set(RUNTIME_SOURCES
    src/main.c
    src/recomp/cpu.c
    src/recomp/dos_compat.c
    src/recomp/hal/input.c
    src/recomp/hal/timer.c
    src/recomp/hal/video.c
    src/recomp/platform/sdl_platform.c
)

add_executable(simearth_recomp ${RUNTIME_SOURCES})

target_include_directories(simearth_recomp PRIVATE
    src
    src/recomp
    src/recomp/gen
)

# =============================================================================
# Generated recompiled code
# =============================================================================

# Generated code under src/recomp/gen (recomp_*.c etc.) is added unoptimised
# by pcrecomp_gen_sources(). It is produced by the project's lift driver
# (tools/run_lift.py, to be written) and is not committed.
file(GLOB _gen_c CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/gen/*.c")
if(_gen_c)
    include(${PCRECOMP}/cmake/pcrecomp_gen.cmake)
    pcrecomp_gen_sources(simearth_recomp)
else()
    message(STATUS "SimEarthRecomp: no generated C in src/recomp/gen yet (scaffold build only)")
endif()

# =============================================================================
# SDL2 (window, input, audio for the DOS HAL platform layer)
# =============================================================================

find_package(SDL2 CONFIG QUIET)
if(TARGET SDL2::SDL2)
    target_link_libraries(simearth_recomp PRIVATE SDL2::SDL2)
    if(TARGET SDL2::SDL2main)
        target_link_libraries(simearth_recomp PRIVATE SDL2::SDL2main)
    endif()
else()
    message(WARNING "SDL2 config package not found; set SDL2_DIR or link SDL2 manually")
endif()
