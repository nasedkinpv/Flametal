# The native engine: original levels and data (dk2_data) run by the game
# core (dk2_game), presented by native_game through the native frontend to
# the Metal host. The one place game rules are developed.
#   cmake -S src/native_game -B build/native-game-release -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.25)
project(dk2_native CXX)
# The same arithmetic on every CPU (ARM fuses multiply-adds by default): the simulation must play the
# same game from the same commands on a Mac, Linux, Windows or in a browser (DetMath.h).
add_compile_options(-ffp-contract=off)
get_filename_component(FLAMETAL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${FLAMETAL_ROOT}=.")  # a release names no path of the machine that built it (__FILE__)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${REPO_ROOT}/cmake/dk2_native_core.cmake")

add_executable(game_core_check
    "${REPO_ROOT}/tests/game_core/check.cpp"
    "${REPO_ROOT}/tests/game_core/data.cpp"
    "${REPO_ROOT}/tests/game_core/movement.cpp"
    "${REPO_ROOT}/tests/game_core/audio.cpp"
    "${REPO_ROOT}/tests/game_core/economy.cpp"
    "${REPO_ROOT}/tests/game_core/scripts.cpp"
    "${REPO_ROOT}/tests/game_core/creatures.cpp"
    "${REPO_ROOT}/tests/game_core/imp_war.cpp"
    "${REPO_ROOT}/tests/game_core/dwarf_work.cpp"
    "${REPO_ROOT}/tests/game_core/hand.cpp"
    "${REPO_ROOT}/tests/game_core/combat.cpp"
    "${REPO_ROOT}/tests/game_core/spells.cpp"
    "${REPO_ROOT}/tests/game_core/ai.cpp"
    "${REPO_ROOT}/tests/game_core/rooms.cpp"
    "${REPO_ROOT}/tests/game_core/defences.cpp"
    "${REPO_ROOT}/tests/game_core/heart.cpp")
target_link_libraries(game_core_check PRIVATE dk2_game_core)
target_compile_options(game_core_check PRIVATE -Wall -Wextra -Werror)
add_executable(kmf_tool "${REPO_ROOT}/tools/kmf/kmf_tool.cpp")  # static meshes for mods: roundtrip, to-obj, from-obj
target_link_libraries(kmf_tool PRIVATE dk2_assets)
target_compile_options(kmf_tool PRIVATE -Wall -Wextra -Werror)
add_executable(ui_check "${REPO_ROOT}/tests/ui/check.cpp")
target_link_libraries(ui_check PRIVATE dk2_ui)
target_compile_options(ui_check PRIVATE -Wall -Wextra -Werror)
# What people built: room sizes, shapes and neighbours across the shipped maps.
add_executable(layout_corpus "${REPO_ROOT}/tests/game_core/layout_corpus.cpp")
target_link_libraries(layout_corpus PRIVATE dk2_game_core)
target_compile_options(layout_corpus PRIVATE -Wall -Wextra -Werror)
add_executable(net_check "${REPO_ROOT}/tests/game_core/net_check.cpp")
target_link_libraries(net_check PRIVATE dk2_game_core)
target_compile_options(net_check PRIVATE -Wall -Wextra -Werror)
if(WIN32)
    target_link_libraries(net_check PRIVATE ws2_32)  # dk2_net/Socket.h: Winsock
endif()
add_executable(game_ai_match "${REPO_ROOT}/tests/game_core/ai_match.cpp")
target_link_libraries(game_ai_match PRIVATE native_game_session)  # GameConfig: a mod's game.toml
target_compile_options(game_ai_match PRIVATE -Wall -Wextra -Werror)
add_executable(dk2map_native "${REPO_ROOT}/tools/dk2map/native.cpp")
target_link_libraries(dk2map_native PRIVATE native_game_session)
target_compile_options(dk2map_native PRIVATE -Wall -Wextra -Werror)
# A map's layout from the BSP dungeon generator (libs/dgen-8dfa5d2, MIT): tools/dk2map/layout.py.
file(GLOB DGEN_SOURCES "${REPO_ROOT}/libs/dgen-8dfa5d2/src/*.cpp")
add_executable(dgen_layout "${REPO_ROOT}/tools/dk2map/dgen_layout.cpp" ${DGEN_SOURCES})
target_include_directories(dgen_layout PRIVATE "${REPO_ROOT}/libs/dgen-8dfa5d2/include")

# PNG decoding for the cursor strips (Data/Sprite.WAD).
add_library(native_lodepng STATIC "${REPO_ROOT}/libs/lodepng-20261102/lodepng.cpp")
target_include_directories(native_lodepng SYSTEM PUBLIC "${REPO_ROOT}/libs/lodepng-20261102")
add_library(native_dr_mp3 STATIC "${REPO_ROOT}/libs/dr_mp3-0.7.5/dr_mp3.cpp")
target_include_directories(native_dr_mp3 SYSTEM PUBLIC "${REPO_ROOT}/libs/dr_mp3-0.7.5")

# The game as a library (GameSession and what it plays with); the viewer and
# the session check are shells over it.
add_library(native_game_session STATIC
    "${REPO_ROOT}/src/native_game/CreatureModels.cpp"
    "${REPO_ROOT}/src/native_game/GltfModel.cpp"
    "${REPO_ROOT}/src/native_game/GameConfig.cpp"
    "${REPO_ROOT}/src/native_game/RoomGeometry.cpp"
    "${REPO_ROOT}/src/native_game/Shadows.cpp"
    "${REPO_ROOT}/src/native_game/MapRenderer.cpp"
    "${REPO_ROOT}/src/native_game/FogOfWar.cpp"
    "${REPO_ROOT}/src/native_game/LiquidShore.cpp"
    "${REPO_ROOT}/src/native_game/Hud.cpp"
    "${REPO_ROOT}/src/native_game/HudCards.cpp"
    "${REPO_ROOT}/src/native_game/HudEventBar.cpp"
    "${REPO_ROOT}/src/native_game/HudOutcome.cpp"
    "${REPO_ROOT}/src/native_game/HudPanel.cpp"
    "${REPO_ROOT}/src/native_game/Indicators.cpp"
    "${REPO_ROOT}/src/native_game/PanelModel.cpp"
    "${REPO_ROOT}/src/native_game/DebugTab.cpp"
    "${REPO_ROOT}/src/native_game/Effects.cpp"
    "${REPO_ROOT}/src/native_game/Campaign.cpp"
    "${REPO_ROOT}/src/native_game/Menu.cpp"
    "${REPO_ROOT}/src/native_game/SaveGame.cpp"
    "${REPO_ROOT}/src/native_game/Audio.cpp"
    "${REPO_ROOT}/src/native_game/MapInput.cpp"
    "${REPO_ROOT}/src/native_game/DungeonLog.cpp"
    "${REPO_ROOT}/src/native_game/ui/PauseMenu.cpp"
    "${REPO_ROOT}/src/native_game/ui/OptionsScreen.cpp"
    "${REPO_ROOT}/src/native_game/ui/MoviesScreen.cpp"
    "${REPO_ROOT}/src/native_game/MoviePlayer.cpp"
    "${REPO_ROOT}/src/native_game/UnlockScene.cpp"
    "${REPO_ROOT}/src/native_game/Settings.cpp"
    "${REPO_ROOT}/src/native_game/GameFolder.cpp"
    "${REPO_ROOT}/src/native_game/Mods.cpp"
    "${REPO_ROOT}/src/native_game/GameSession.cpp"
    "${REPO_ROOT}/src/native_game/GameSessionAdvisor.cpp"
    "${REPO_ROOT}/src/native_game/GameSessionMusic.cpp")
target_include_directories(native_game_session PUBLIC "${REPO_ROOT}/src" "${REPO_ROOT}/src/shared" "${REPO_ROOT}/src/native_game")
target_link_libraries(native_game_session PUBLIC dk2_game_core dk2_ui native_frontend dk2_assets native_lodepng native_dr_mp3)
if(WIN32)
    target_link_libraries(native_game_session PUBLIC ws2_32)  # dk2_net/Socket.h: Winsock
endif()
if(APPLE)
    target_link_libraries(native_game_session PUBLIC "-framework AudioToolbox" "-framework CoreFoundation")
endif()
target_compile_options(native_game_session PRIVATE -Wall -Wextra -Werror)

# A level played with no window or renderer (the app is src/native_host).
add_executable(session_check "${REPO_ROOT}/tests/session/check.cpp")
target_link_libraries(session_check PRIVATE native_game_session)
target_compile_options(session_check PRIVATE -Wall -Wextra -Werror)
add_executable(net_session_check "${REPO_ROOT}/tests/session/net_check.cpp")
target_link_libraries(net_session_check PRIVATE native_game_session)
target_compile_options(net_session_check PRIVATE -Wall -Wextra -Werror)

add_executable(map_pick_check "${REPO_ROOT}/tests/session/map_pick.cpp")
target_link_libraries(map_pick_check PRIVATE native_game_session)
target_compile_options(map_pick_check PRIVATE -Wall -Wextra -Werror)

add_executable(possess_touch_check "${REPO_ROOT}/tests/session/possess_touch.cpp")
target_link_libraries(possess_touch_check PRIVATE native_game_session)
target_compile_options(possess_touch_check PRIVATE -Wall -Wextra -Werror)

add_executable(debug_tab_check "${REPO_ROOT}/tests/session/debug_tab.cpp")  # mods/debug's tab, its commands and their replay
target_link_libraries(debug_tab_check PRIVATE native_game_session)
target_compile_options(debug_tab_check PRIVATE -Wall -Wextra -Werror)

add_executable(model_mods_check "${REPO_ROOT}/tests/session/model_mods.cpp")  # the mods' skinned models against ModelClips.h
target_link_libraries(model_mods_check PRIVATE native_game_session)
target_compile_options(model_mods_check PRIVATE -Wall -Wextra -Werror)

