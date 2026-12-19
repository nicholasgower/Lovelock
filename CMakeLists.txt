# =============================================================================
# SimEarthRecomp - CMakeLists.txt
#
# 16-bit DOS static recompilation project built with pcrecomp. The host is a
# native executable (MSVC or gcc/clang) that runs lifted 16-bit code against
# the runtime/recomp16 DOS compatibility layer (vendored under src/recomp/).
# =============================================================================

cmake_minimum_required(VERSION 3.20)

project(SimEarthRecomp VERSION 0.3.0 LANGUAGES C)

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
    src/recomp/runtime16.c
    src/recomp/video.c
    src/recomp/audio.c
    src/recomp/enhancements.c
)

add_executable(simearth_recomp ${RUNTIME_SOURCES})

target_compile_definitions(simearth_recomp PRIVATE
    RECOMP_MEM_HOOK
    RECOMP_TRACE
    RECOMP_IRQ
    SIMEARTH_VERSION="${PROJECT_VERSION}"
)

target_include_directories(simearth_recomp PRIVATE
    src
    src/recomp
    src/recomp/gen
)

if(WIN32)
    target_link_libraries(simearth_recomp PRIVATE winmm user32 gdi32)
endif()

# Interactive window/input: prefer SDL2 when a development package is found
# (cross-platform Linux/macOS and MSYS2/MinGW builds); otherwise the Windows
# host falls back to its built-in Win32 GDI window, or a headless build.
option(SIMEARTH_USE_SDL2 "Use SDL2 window/input when available" ON)
set(_sdl_found FALSE)
if(SIMEARTH_USE_SDL2)
    find_package(SDL2 CONFIG QUIET)
    if(TARGET SDL2::SDL2)
        target_link_libraries(simearth_recomp PRIVATE SDL2::SDL2)
        target_compile_definitions(simearth_recomp PRIVATE SIMEARTH_USE_SDL2 SDL_MAIN_HANDLED)
        set(_sdl_found TRUE)
    elseif(TARGET SDL2::SDL2-static)
        target_link_libraries(simearth_recomp PRIVATE SDL2::SDL2-static)
        target_compile_definitions(simearth_recomp PRIVATE SIMEARTH_USE_SDL2 SDL_MAIN_HANDLED)
        set(_sdl_found TRUE)
    else()
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(SDL2 QUIET sdl2)
            if(SDL2_FOUND)
                target_include_directories(simearth_recomp PRIVATE ${SDL2_INCLUDE_DIRS})
                target_compile_options(simearth_recomp PRIVATE ${SDL2_CFLAGS_OTHER})
                target_link_directories(simearth_recomp PRIVATE ${SDL2_LIBRARY_DIRS})
                target_link_libraries(simearth_recomp PRIVATE ${SDL2_LIBRARIES})
                target_compile_definitions(simearth_recomp PRIVATE SIMEARTH_USE_SDL2 SDL_MAIN_HANDLED)
                set(_sdl_found TRUE)
            endif()
        endif()
    endif()
    if(_sdl_found)
        message(STATUS "SimEarthRecomp: using SDL2 for window/input")
    else()
        message(STATUS "SimEarthRecomp: SDL2 not found; using Win32 GDI window or headless")
    endif()
endif()
find_package(Threads REQUIRED)
target_link_libraries(simearth_recomp PRIVATE Threads::Threads)

# =============================================================================
# Generated recompiled code
# =============================================================================

# Generated code under src/recomp/gen (recomp_*.c, recomp_all.h,
# recomp_symbols.h/.c etc.) is added unoptimised by the build.  It is produced
# by the project's lift driver (tools/lift_simearth.py) and is not committed.
# recomp_symbols.c matches recomp_*.c and is compiled with the chunks; the
# generated header is also on the include path below.
file(GLOB _gen_c CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/gen/recomp_*.c")
if(_gen_c)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/gen/recomp_symbols.h" OR
       NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/gen/recomp_symbols.c")
        message(FATAL_ERROR "SimEarthRecomp: generated symbol metadata missing (src/recomp/gen/recomp_symbols.h/.c); run py -3.14 tools/lift_simearth.py first")
    endif()
    target_sources(simearth_recomp PRIVATE ${_gen_c})
    if(MSVC)
        set_source_files_properties(${_gen_c} PROPERTIES COMPILE_OPTIONS "/w")
    else()
        set_source_files_properties(${_gen_c} PROPERTIES COMPILE_OPTIONS "-w")
    endif()
else()
    message(FATAL_ERROR "SimEarthRecomp: no generated C in src/recomp/gen; run py -3.14 tools/lift_simearth.py first")
endif()
