# Layered: unified native PC port of Armored Core 3 (SLUS-20435) and
# Silent Line: Armored Core (SLUS-20644), built on ps2-port-engine.
#
# Drives a single unified executable (`layered`) containing both games behind
# one engine, one VU recompiler table, and one runtime game selector.
# Use scripts/build_layered.py to run extract -> analyze -> lift -> build.

cmake_minimum_required(VERSION 3.20)
project(layered LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)
endif()

# The version: games/ac3/game.json's (scripts/release.py checks games/ac3sl's matches).
set(LAYERED_GAME_JSON ${CMAKE_CURRENT_LIST_DIR}/games/ac3/game.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${LAYERED_GAME_JSON})
file(READ ${LAYERED_GAME_JSON} _layered_game_json)
string(JSON LAYERED_VERSION GET ${_layered_game_json} version)
set(LAYERED_BUILD_GAMES "both" CACHE STRING "Which games to link into layered: both, ac3, or ac3sl")
set_property(CACHE LAYERED_BUILD_GAMES PROPERTY STRINGS "both" "ac3" "ac3sl")
set(LAYERED_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/generated" CACHE PATH
    "Directory with namespace-wrapped lifted sources, dispatch tables, and VU programs")

string(TOLOWER "${LAYERED_BUILD_GAMES}" _layered_games_lower)
set(LAYERED_INCLUDE_AC3 OFF)
set(LAYERED_INCLUDE_AC3SL OFF)
if(_layered_games_lower STREQUAL "both")
    set(LAYERED_INCLUDE_AC3 ON)
    set(LAYERED_INCLUDE_AC3SL ON)
elseif(_layered_games_lower STREQUAL "ac3")
    set(LAYERED_INCLUDE_AC3 ON)
elseif(_layered_games_lower STREQUAL "ac3sl")
    set(LAYERED_INCLUDE_AC3SL ON)
else()
    message(FATAL_ERROR "LAYERED_BUILD_GAMES must be 'both', 'ac3', or 'ac3sl' (got '${LAYERED_BUILD_GAMES}')")
endif()

# Match ps2-port-engine's static CRT & deterministic float/path flags.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    get_filename_component(repo_root ${CMAKE_CURRENT_LIST_DIR} ABSOLUTE)
    file(TO_NATIVE_PATH "${repo_root}/" repo_root_native)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_compile_options("/clang:-ffile-prefix-map=${repo_root}/="
                            "/clang:-ffile-prefix-map=${repo_root_native}="
                            "/clang:-ffp-contract=off")
    else()
        add_compile_options("/d1trimfile:${repo_root_native}")
    endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    get_filename_component(repo_root ${CMAKE_CURRENT_LIST_DIR} ABSOLUTE)
    add_compile_options("-ffile-prefix-map=${repo_root}/=" -ffp-contract=off)
endif()

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/engine/host ${CMAKE_BINARY_DIR}/ps2host)
include(${CMAKE_CURRENT_LIST_DIR}/engine/cmake/steam_audio.cmake)

# The Affogato UI's embedded fonts (OFL) and brand art (the in-window launcher), and the
# in-game settings panel's catalog (launcher/settings.json, the Python launcher's).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(LAYERED_LAUNCHER_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/launcher_generated)
set(LAYERED_LAUNCHER_FONTS_INC ${LAYERED_LAUNCHER_GEN_DIR}/launcher_fonts.inc)
set(LAYERED_LAUNCHER_ART_INC ${LAYERED_LAUNCHER_GEN_DIR}/launcher_art.inc)
set(LAYERED_SETTINGS_CATALOG_INC ${LAYERED_LAUNCHER_GEN_DIR}/settings_catalog.inc)
set(LAYERED_SETTINGS_JSON ${CMAKE_CURRENT_LIST_DIR}/launcher/settings.json)
set(LAYERED_FONTS_DIR ${CMAKE_CURRENT_LIST_DIR}/port/fonts)
set(LAYERED_ART_LOGO ${CMAKE_CURRENT_LIST_DIR}/docs/brand/logo/layered-logo-dark.png)
add_custom_command(
    OUTPUT ${LAYERED_LAUNCHER_FONTS_INC} ${LAYERED_LAUNCHER_ART_INC} ${LAYERED_SETTINGS_CATALOG_INC}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/port/gen_launcher_assets.py
            --fonts ${LAYERED_FONTS_DIR}
            --out-fonts ${LAYERED_LAUNCHER_FONTS_INC}
            --art-logo ${LAYERED_ART_LOGO}
            --out-art ${LAYERED_LAUNCHER_ART_INC}
            --catalog ${LAYERED_SETTINGS_JSON}
            --out-catalog ${LAYERED_SETTINGS_CATALOG_INC}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/port/gen_launcher_assets.py
            ${LAYERED_FONTS_DIR}/orbitron-700.ttf
            ${LAYERED_FONTS_DIR}/orbitron-900.ttf
            ${LAYERED_FONTS_DIR}/rajdhani-600.ttf
            ${LAYERED_FONTS_DIR}/rajdhani-700.ttf
            ${LAYERED_ART_LOGO}
            ${LAYERED_SETTINGS_JSON}
    COMMENT "Generating the Layered Affogato UI's fonts, art and settings catalog")

set(LAYERED_PORT_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/port/layered_main.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/common_overrides.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/launcher.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/fmv.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/widescreen.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/high_fps.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/fs.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/ads.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/apm.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/vag.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/sdr.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/syn.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/seq.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/mixer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/spatial.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/affogato_ui.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/controls.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/mouse_camera.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/prompts.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/purge.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/save_import.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/settings_panel.cpp
    ${LAYERED_LAUNCHER_FONTS_INC}
    ${LAYERED_LAUNCHER_ART_INC}
    ${LAYERED_SETTINGS_CATALOG_INC}
)
if(WIN32)
    list(APPEND LAYERED_PORT_SOURCES ${CMAKE_CURRENT_LIST_DIR}/port/layered.rc)
    # The resource compiler doesn't track the .ico, so a reused build tree would keep the old one.
    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/port/layered.rc PROPERTIES
        OBJECT_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/assets/icon.ico)
endif()

# The window icon: assets/icon.png's bytes as a C++ array (layered_icon.inc).
set(LAYERED_ICON_PNG ${CMAKE_CURRENT_LIST_DIR}/assets/icon.png)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${LAYERED_ICON_PNG})
file(READ ${LAYERED_ICON_PNG} _layered_icon_hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _layered_icon_bytes "${_layered_icon_hex}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/layered_icon.inc
     "namespace layered {\ninline constexpr unsigned char kIconPng[] = {${_layered_icon_bytes}};\n}\n")

set(LAYERED_GEN_SOURCES "")

if(LAYERED_INCLUDE_AC3)
    list(APPEND LAYERED_PORT_SOURCES ${CMAKE_CURRENT_LIST_DIR}/port/ac3/ac3_overrides.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3/ac3_fmv.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3/ac3_widescreen.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3/ac3_sound.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3/ac3_high_fps.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3/ac3_mouse.cpp)
    file(GLOB LAYERED_AC3_GEN CONFIGURE_DEPENDS "${LAYERED_GENERATED_DIR}/ac3/*.cpp")
    if(NOT LAYERED_AC3_GEN)
        message(FATAL_ERROR
            "No generated AC3 sources in ${LAYERED_GENERATED_DIR}/ac3. "
            "Run: python3 scripts/build_layered.py pipeline --games ${LAYERED_BUILD_GAMES}")
    endif()
    list(APPEND LAYERED_GEN_SOURCES ${LAYERED_AC3_GEN})
endif()

if(LAYERED_INCLUDE_AC3SL)
    list(APPEND LAYERED_PORT_SOURCES ${CMAKE_CURRENT_LIST_DIR}/port/ac3sl/ac3sl_overrides.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3sl/ac3sl_fmv.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3sl/ac3sl_widescreen.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3sl/ac3sl_sound.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3sl/ac3sl_high_fps.cpp
                                      ${CMAKE_CURRENT_LIST_DIR}/port/ac3sl/ac3sl_mouse.cpp)
    file(GLOB LAYERED_AC3SL_GEN CONFIGURE_DEPENDS "${LAYERED_GENERATED_DIR}/ac3sl/*.cpp")
    if(NOT LAYERED_AC3SL_GEN)
        message(FATAL_ERROR
            "No generated Silent Line sources in ${LAYERED_GENERATED_DIR}/ac3sl. "
            "Run: python3 scripts/build_layered.py pipeline --games ${LAYERED_BUILD_GAMES}")
    endif()
    list(APPEND LAYERED_GEN_SOURCES ${LAYERED_AC3SL_GEN})
endif()

file(GLOB LAYERED_VU_GEN CONFIGURE_DEPENDS "${LAYERED_GENERATED_DIR}/vu/*.cpp")
list(APPEND LAYERED_GEN_SOURCES ${LAYERED_VU_GEN})

add_executable(layered
    ${LAYERED_PORT_SOURCES}
    ${LAYERED_GEN_SOURCES}
)

if(TARGET ps2_cpu_check)
    target_link_libraries(layered PRIVATE ps2_cpu_check)
endif()
target_link_libraries(layered PRIVATE ps2host steamaudio_headers)
target_include_directories(layered PRIVATE ${CMAKE_CURRENT_LIST_DIR}/port ${CMAKE_CURRENT_BINARY_DIR} ${LAYERED_LAUNCHER_GEN_DIR})

target_compile_definitions(layered PRIVATE
    LAYERED_VERSION="${LAYERED_VERSION}"
    LAYERED_GITHUB="Zexyen/Layered"
    LAYERED_RELEASE="Layered-PC"
    LAYERED_TARGET="layered"
    LAYERED_HAS_AC3=$<BOOL:${LAYERED_INCLUDE_AC3}>
    LAYERED_HAS_AC3SL=$<BOOL:${LAYERED_INCLUDE_AC3SL}>
)

if(UNIX AND NOT APPLE AND NOT ANDROID)
    target_link_libraries(layered PRIVATE dl)
endif()
ps2_copy_steam_audio_runtime(layered)
if(WIN32)
    target_link_libraries(layered PRIVATE comdlg32 winhttp shell32 ole32)
    if(MSVC)
        target_link_options(layered PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:Ps2CheckedStart
                                            /DEBUG /OPT:REF /OPT:ICF "/PDBALTPATH:%_PDB%")
        target_compile_options(layered PRIVATE /Z7)
    endif()
endif()

# The native sound core's tests (port/sound/test_sound_mixer.cpp, from Deimos):
#   cmake --build <dir> --target layered_sound_tests && <dir>/layered_sound_tests
set(LAYERED_SOUND_SOURCES ${LAYERED_PORT_SOURCES})
list(FILTER LAYERED_SOUND_SOURCES INCLUDE REGEX "/port/sound/")
add_executable(layered_sound_tests EXCLUDE_FROM_ALL ${LAYERED_SOUND_SOURCES}
    ${CMAKE_CURRENT_LIST_DIR}/port/sound/test_sound_mixer.cpp)
target_include_directories(layered_sound_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/engine/host/src)
target_link_libraries(layered_sound_tests PRIVATE ps2host steamaudio_headers)
ps2_copy_steam_audio_runtime(layered_sound_tests)

# port/fmv.cpp's column-major IPU macroblock packing:
#   cmake --build <dir> --target layered_fmv_tests && <dir>/layered_fmv_tests
add_executable(layered_fmv_tests EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/port/fmv.cpp ${CMAKE_CURRENT_LIST_DIR}/port/test_fmv.cpp)
target_include_directories(layered_fmv_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/port)
target_link_libraries(layered_fmv_tests PRIVATE ps2host)

# port/high_fps.cpp's blending and camera cuts:
#   cmake --build <dir> --target layered_high_fps_tests && <dir>/layered_high_fps_tests
add_executable(layered_high_fps_tests EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/port/high_fps.cpp ${CMAKE_CURRENT_LIST_DIR}/port/test_high_fps.cpp)
target_include_directories(layered_high_fps_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/port)
target_link_libraries(layered_high_fps_tests PRIVATE ps2host)

# port/prompts.cpp's dynamic controller prompts:
#   cmake --build <dir> --target layered_prompts_tests && <dir>/layered_prompts_tests
add_executable(layered_prompts_tests EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/port/prompts.cpp ${CMAKE_CURRENT_LIST_DIR}/port/test_prompts.cpp)
target_include_directories(layered_prompts_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/port)
target_link_libraries(layered_prompts_tests PRIVATE ps2host)

# port/mouse_camera.cpp's native raw mouse camera & weapon bindings, and port/controls.cpp's controller layouts:
#   cmake --build <dir> --target layered_mouse_tests && <dir>/layered_mouse_tests
add_executable(layered_mouse_tests EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/port/controls.cpp ${CMAKE_CURRENT_LIST_DIR}/port/mouse_camera.cpp
    ${CMAKE_CURRENT_LIST_DIR}/port/test_mouse_camera.cpp)
target_include_directories(layered_mouse_tests PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/port
    ${CMAKE_CURRENT_LIST_DIR}/engine/host/include
    ${CMAKE_CURRENT_LIST_DIR}/engine/runtime/include)

# port/widescreen.cpp's GIF packet placement and UV normalization:
#   cmake --build <dir> --target layered_widescreen_tests && <dir>/layered_widescreen_tests
add_executable(layered_widescreen_tests EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/port/widescreen.cpp ${CMAKE_CURRENT_LIST_DIR}/port/test_widescreen.cpp)
target_include_directories(layered_widescreen_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/port)
target_link_libraries(layered_widescreen_tests PRIVATE ps2host)

# port/save_import.cpp's card images and .psu files:
#   cmake --build <dir> --target layered_save_import_tests && <dir>/layered_save_import_tests
add_executable(layered_save_import_tests EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/port/save_import.cpp ${CMAKE_CURRENT_LIST_DIR}/port/test_save_import.cpp)
target_include_directories(layered_save_import_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/port)
target_link_libraries(layered_save_import_tests PRIVATE ps2host)
