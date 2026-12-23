# =============================================================================
# Lovelock - CMakeLists.txt
#
# 16-bit DOS static recompilation project built with pcrecomp. The host is a
# native executable (MSVC or gcc/clang) that runs lifted 16-bit code against
# the runtime/recomp16 DOS compatibility layer (vendored under src/recomp/).
# =============================================================================

cmake_minimum_required(VERSION 3.20)

project(Lovelock VERSION 0.7.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)

# MSVC: link the static C runtime, as scripts/build.ps1 does (cl's default).
# To override, pass -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL.
if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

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
else()
    # GCC and Clang fuse a*b+c into one instruction on ARM64 but not on baseline
    # x86-64, which changes synthesized audio samples.  Keep both the same.
    add_compile_options(-ffp-contract=off)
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
    src/recomp/file_dialog.c
    src/recomp/crash_report.c
    src/recomp/host_ui.c
)

# Host feature modules: every src/recomp/host/*.c is built automatically, here,
# in scripts/build.ps1 and in the player build (src/setup/lovelock_setup.c).
file(GLOB _host_c CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/host/*.c")

add_executable(Lovelock ${RUNTIME_SOURCES} ${_host_c})

target_compile_definitions(Lovelock PRIVATE
    RECOMP_MEM_HOOK
    RECOMP_TRACE
    RECOMP_IRQ
    SIMEARTH_VERSION="${PROJECT_VERSION}"
)

target_include_directories(Lovelock PRIVATE
    src
    src/recomp
    src/recomp/gen
)

if(WIIU)
    # Wii U cross build (devkitPro/devkitPPC + wut + SDL2 Wii U port).
    # Invoke CMake through $DEVKITPRO/portlibs/wiiu/bin/powerpc-eabi-cmake,
    # which selects the CafeOS toolchain (WiiU.cmake sets WIIU).
    message(STATUS "Lovelock: Wii U target (devkitPro=${DEVKITPRO})")
    target_include_directories(Lovelock PRIVATE
        ${DEVKITPRO}/portlibs/wiiu/include
        ${DEVKITPRO}/portlibs/wiiu/include/SDL2
    )
    target_link_directories(Lovelock PRIVATE
        ${DEVKITPRO}/portlibs/wiiu/lib
        ${DEVKITPRO}/portlibs/ppc/lib
    )
    target_compile_definitions(Lovelock PRIVATE SIMEARTH_USE_SDL2 SDL_MAIN_HANDLED)
    target_compile_options(Lovelock PRIVATE -Wno-scalar-storage-order)
    target_link_libraries(Lovelock PRIVATE SDL2 wut)

    wut_create_rpx(Lovelock)

    # Optional WUHB bundle: point SIMEARTH_WIIU_CONTENT at a directory with
    # the user's SimEarth files staged (scripts/build_wiiu.ps1 does this under
    # work/wiiu/content); the WUHB embeds them read-only at /vol/content.
    set(SIMEARTH_WIIU_CONTENT "" CACHE PATH
        "Staged content directory (SimEarth game files) embedded into Lovelock.wuhb")
    if(SIMEARTH_WIIU_CONTENT AND EXISTS "${SIMEARTH_WIIU_CONTENT}")
        set(SIMEARTH_WIIU_ASSET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/work/wiiu/assets"
            CACHE PATH "Generated Wii U WUHB icon/TV/DRC PNG directory")
        set(_wiiu_asset_args)
        if(EXISTS "${SIMEARTH_WIIU_ASSET_DIR}/icon.png")
            list(APPEND _wiiu_asset_args ICON "${SIMEARTH_WIIU_ASSET_DIR}/icon.png")
        endif()
        if(EXISTS "${SIMEARTH_WIIU_ASSET_DIR}/tv.png")
            list(APPEND _wiiu_asset_args TVSPLASH "${SIMEARTH_WIIU_ASSET_DIR}/tv.png")
        endif()
        if(EXISTS "${SIMEARTH_WIIU_ASSET_DIR}/drc.png")
            list(APPEND _wiiu_asset_args DRCSPLASH "${SIMEARTH_WIIU_ASSET_DIR}/drc.png")
        endif()
        if(NOT _wiiu_asset_args)
            message(STATUS "Lovelock: WUHB icon/splash assets not found in ${SIMEARTH_WIIU_ASSET_DIR}; run tools/make_wiiu_art.py")
        endif()
        wut_create_wuhb(Lovelock_wuhb
            TARGET Lovelock
            OUTPUT "${CMAKE_BINARY_DIR}/Lovelock.wuhb"
            CONTENT "${SIMEARTH_WIIU_CONTENT}"
            NAME "Lovelock"
            SHORTNAME "Lovelock"
            AUTHOR "Lovelock contributors"
            ${_wiiu_asset_args}
        )
    else()
        message(STATUS "Lovelock: SIMEARTH_WIIU_CONTENT unset/missing; building Lovelock.rpx only")
    endif()
else()
if(WIN32)
    # Executable, window, taskbar and Alt-Tab icon (tools/make_app_icon.py).
    enable_language(RC)
    target_sources(Lovelock PRIVATE src/recomp/host/lovelock.rc)
    set_source_files_properties(src/recomp/host/lovelock.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/host/lovelock.ico")
    target_link_libraries(Lovelock PRIVATE winmm user32 gdi32 comdlg32 shell32)
endif()

# Window and input: SDL2.  OFF gives the Win32 GDI window on Windows, which has no
# gamepad support, and a headless program elsewhere.
option(SIMEARTH_USE_SDL2 "Use SDL2 for the window, input and gamepads" ON)
set(_sdl_found FALSE)
if(SIMEARTH_USE_SDL2)
    if(MSVC)    # scripts/get_sdl_windows.py
        file(GLOB _sdl_msvc "${CMAKE_CURRENT_SOURCE_DIR}/work/release_tools/sdl-msvc/SDL2-*")
        list(APPEND CMAKE_PREFIX_PATH ${_sdl_msvc})
    endif()
    find_package(SDL2 CONFIG QUIET)
    if(TARGET SDL2::SDL2)
        target_link_libraries(Lovelock PRIVATE SDL2::SDL2)
        if(MSVC)
            add_custom_command(TARGET Lovelock POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:Lovelock>)
        endif()
        target_compile_definitions(Lovelock PRIVATE SIMEARTH_USE_SDL2 SDL_MAIN_HANDLED)
        set(_sdl_found TRUE)
    elseif(TARGET SDL2::SDL2-static)
        target_link_libraries(Lovelock PRIVATE SDL2::SDL2-static)
        target_compile_definitions(Lovelock PRIVATE SIMEARTH_USE_SDL2 SDL_MAIN_HANDLED)
        set(_sdl_found TRUE)
    else()
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(SDL2 QUIET sdl2)
            if(SDL2_FOUND)
                target_include_directories(Lovelock PRIVATE ${SDL2_INCLUDE_DIRS})
                target_compile_options(Lovelock PRIVATE ${SDL2_CFLAGS_OTHER})
                target_link_directories(Lovelock PRIVATE ${SDL2_LIBRARY_DIRS})
                target_link_libraries(Lovelock PRIVATE ${SDL2_LIBRARIES})
                target_compile_definitions(Lovelock PRIVATE SIMEARTH_USE_SDL2 SDL_MAIN_HANDLED)
                set(_sdl_found TRUE)
            endif()
        endif()
    endif()
    if(_sdl_found)
        message(STATUS "Lovelock: using SDL2 for window/input")
    elseif(WIN32)
        message(FATAL_ERROR "Lovelock: SDL2 not found.  For MSVC, run "
            "'py -3.14 scripts/get_sdl_windows.py'; for MinGW, install its SDL2 package or set "
            "CMAKE_PREFIX_PATH.  To build the Win32 GDI window instead, without gamepad "
            "support, pass -DSIMEARTH_USE_SDL2=OFF.")
    else()
        message(STATUS "Lovelock: SDL2 not found; building a headless program")
        if(APPLE)
            message(WARNING "Lovelock: without SDL2 this macOS build has no window. "
                "Run 'brew install sdl2', or pass -DSIMEARTH_USE_SDL2=OFF for a headless build.")
        endif()
    endif()
endif()

# macOS: Lovelock.app with AppKit file dialogs.  Headless builds stay a plain
# program and need neither (docs/MACOS.md).
if(APPLE AND _sdl_found)
    enable_language(OBJC)
    target_sources(Lovelock PRIVATE src/recomp/host/mac_app.m)
    set_source_files_properties(src/recomp/host/mac_app.m PROPERTIES
        COMPILE_OPTIONS "-fobjc-arc")
    target_compile_definitions(Lovelock PRIVATE LOVELOCK_MAC_APP)
    target_link_libraries(Lovelock PRIVATE
        "-framework AppKit" "-framework UniformTypeIdentifiers")
    set(LOVELOCK_MACOS_MIN "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    if(NOT LOVELOCK_MACOS_MIN)
        set(LOVELOCK_MACOS_MIN 11.0)
    endif()
    set_target_properties(Lovelock PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME Lovelock
        MACOSX_BUNDLE_GUI_IDENTIFIER io.github.nicholasgower.lovelock
        MACOSX_BUNDLE_ICON_FILE lovelock.icns
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_icns "${CMAKE_CURRENT_BINARY_DIR}/lovelock.icns")
    add_custom_command(OUTPUT "${_icns}"
        COMMAND Python3::Interpreter
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_app_icon.py" --icns "${_icns}"
        DEPENDS tools/make_app_icon.py
        VERBATIM)
    target_sources(Lovelock PRIVATE "${_icns}")
    set_source_files_properties("${_icns}" PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources)
endif()
find_package(Threads REQUIRED)
target_link_libraries(Lovelock PRIVATE Threads::Threads)
endif()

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
        message(FATAL_ERROR "Lovelock: generated symbol metadata missing (src/recomp/gen/recomp_symbols.h/.c); run py -3.14 tools/lift_simearth.py first")
    endif()
    target_sources(Lovelock PRIVATE ${_gen_c})
    if(MSVC)
        set_source_files_properties(${_gen_c} PROPERTIES COMPILE_OPTIONS "/w")
    elseif(WIIU)
        # The lifted chunks are huge; -O1 keeps cross-compile time/RPX size
        # reasonable on the 1.24 GHz Espresso while still optimizing.
        set_source_files_properties(${_gen_c} PROPERTIES COMPILE_OPTIONS "-w;-O1")
    else()
        set_source_files_properties(${_gen_c} PROPERTIES COMPILE_OPTIONS "-w")
    endif()
else()
    message(FATAL_ERROR "Lovelock: no generated C in src/recomp/gen; run py -3.14 tools/lift_simearth.py first")
endif()
