# Build Flametal

[Engine map](ARCHITECTURE.md) · [Tests and contributions](../CONTRIBUTING.md) · [Map tools](MAPS.md)

Run these commands from the checkout root. There is no top-level CMake project:
choose the simulation and tools, the Apple host or the WebGPU host. Build outputs
go under `build/`; downloaded dependencies go under `.cache/deps/`.

## First check without the game

Use CMake 3.25+, a C++17 compiler and Python 3.11+ for the tools. No game files,
display server, SDL or GPU are needed here.

```sh
cmake -S src/native_game -B build/native-game-release -DCMAKE_BUILD_TYPE=Release
cmake --build build/native-game-release --target model_mods_check dk2map_native -j4
build/native-game-release/model_mods_check mods
python3 tools/mods_list.py --check
python3 tools/check_docs.py
```

The first check reads the example GLB, resolves animation clips and checks cards
and credits. The Python checks verify the catalog and local documentation links.
If a change updates a mod manifest, regenerate the catalog with `python3 tools/mods_list.py`.

## With your game data

Set `GAME` to the **installation root** of your own GOG 1.7 copy, not its
`Data` or maps directory. Look for `Data/editor/Rooms.kwd` and `DK2TextureCache`.
Keep saves, packs and generated maps outside this folder.

```sh
export GAME="/path/to/Dungeon Keeper 2"
cmake --build build/native-game-release --target game_core_check session_check -j4
build/native-game-release/game_core_check "$GAME" --group rooms
build/native-game-release/session_check "$GAME" config/native-render.toml
python3 tools/dk2map/dk2map.py check tools/dk2map/examples/Duel.toml --game "$GAME"
```

The last command compiles a map, reads it back and advances a real simulation.
Neither the checks nor the player launch the original executable.

## Platforms

| Target | Path | Current scope |
|---|---|---|
| Apple silicon Mac | Metal 4, macOS 26 | Desktop player; M1/M2 use projected creature shadows |
| iPad | Metal 4, iPadOS 26 | Separate app target; building unsigned is not installing |
| Linux x86-64 / arm64 | SDL3 + wgpu-native | Desktop player; no hardware-traced shadows |
| Windows x86-64 | SDL3 + wgpu-native | Cross-built with MinGW; gameplay still needs a Windows test |
| Browser | Emscripten + WebGPU | Checked in Chrome; single-threaded, no network games or bundled GLB mods |

Desktop network games use a direct address, not a lobby. Use matching versions, game
data and gameplay mods. The game ends if the host leaves. For campaign and simulation
limits see [what the tests establish](ARCHITECTURE.md#what-the-tests-establish).

### macOS

Use Xcode 26 with a macOS 26 SDK and CMake. The wrapper builds checks, map and mesh
tools and the Metal app. It does not run the tests for you.

```sh
tools/native/build.zsh
python3 tools/native/run_level.py --game "$GAME" --menu
```

For a single level replace `--menu` with `--level Level1`. The binary is
`build/native-host-release/native_play`. Use `--choose-game` with the desktop
binary if the stored game folder has moved.

### Linux

Use Clang, CMake, Ninja, curl, unzip and the SDL3 development files. The script
fetches the pinned wgpu-native build. To build SDL3 locally instead, see
[the Linux job](../.github/workflows/ci.yml) for the development packages and
`CMAKE_PREFIX_PATH`.

```sh
tools/native/build_webgpu.sh
build/native-webgpu-release/native_play_webgpu --game "$GAME" --menu \
  --render-config config/native-render.toml --mods-root mods
```

Without Ninja the script uses Make and appends `-make` to the build directory.

### Browser

With Emscripten 4.0.10+, CMake and Ninja on PATH:

```sh
tools/native/build_web.sh
python3 -m http.server --bind 127.0.0.1 -d build/native-webgpu-web 8000
```

Open [localhost](http://127.0.0.1:8000/) in a WebGPU-capable browser. Select your
game folder when asked. The page copies the data to local site storage. Clearing
site data can remove that copy and local progress.

### Windows and iPad

The [build workflow](../.github/workflows/ci.yml) is the recipe: the Windows job uses
the [MinGW toolchain](../cmake/toolchain-mingw64.cmake) on Linux; the Apple job generates
an Xcode project and compiles `DK2iPad` without signing. A successful build is not a
play test. If you have hardware, try Level1 and report the OS, GPU, build and first
visible difference. Please do not upload the installation or a save.
