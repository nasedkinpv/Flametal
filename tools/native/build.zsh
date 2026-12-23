#!/bin/zsh
# Build the native game: the engine's checks (src/native_game) and the app
# (src/native_host: native_play, the game and its Metal 4 renderer).
# Usage: tools/native/build.zsh [Release|Debug|ASan]
set -euo pipefail
readonly ROOT="${0:A:h:h:h}"
readonly KIND="${1:-Release}"

case "${KIND}" in
  Release) extra=(-DCMAKE_BUILD_TYPE=Release) ;;
  Debug)   extra=(-DCMAKE_BUILD_TYPE=Debug) ;;
  ASan)    extra=(-DCMAKE_BUILD_TYPE=Debug
                  '-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all'
                  '-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined') ;;
  *) print -u2 "usage: $0 [Release|Debug|ASan]"; exit 2 ;;
esac

readonly ENGINE="${ROOT}/build/native-game-${KIND:l}"
cmake -S "${ROOT}/src/native_game" -B "${ENGINE}" "${extra[@]}" >/dev/null
cmake --build "${ENGINE}" -j "$(sysctl -n hw.ncpu)" --target game_core_check game_ai_match net_check ui_check session_check net_session_check \
  debug_tab_check map_pick_check possess_touch_check model_mods_check kmf_tool dk2map_native dgen_layout
print -- "checks:   ${ENGINE}/{game_core_check,ui_check,session_check,debug_tab_check,map_pick_check,possess_touch_check,model_mods_check,game_ai_match,net_check,net_session_check}"
print -- "tools:    ${ENGINE}/{kmf_tool,dk2map_native,dgen_layout}"

readonly APP="${ROOT}/build/native-host-${KIND:l}"
cmake -S "${ROOT}/src/native_host" -B "${APP}" "${extra[@]}" >/dev/null
cmake --build "${APP}" -j "$(sysctl -n hw.ncpu)"
print -- "game:     ${APP}/native_play"
