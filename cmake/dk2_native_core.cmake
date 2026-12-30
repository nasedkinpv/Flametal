# The native engine's libraries, shared by src/native_game and src/native_host: texture decoding,
# data banks and lighting, the game core (dk2_data + dk2_game), asset
# decoders and the frontend (render layer, camera, input, render config).
# Expects REPO_ROOT. Included once per project.
include_guard(GLOBAL)

foreach(_nss_texture_component IDCT COLOR DC ENTRY CACHE)
    set(NATIVE_TEXTURE_${_nss_texture_component}_BUILD_COMPONENT ON)
endforeach()
add_subdirectory("${REPO_ROOT}/src/shared/dk2_texture" "${CMAKE_BINARY_DIR}/native_texture")

# Portable data banks and the native lighting pass (no Scene dependency).
add_library(dk2_render_lighting STATIC
    ${REPO_ROOT}/src/shared/dk2_data/TerrainBank.cpp
    ${REPO_ROOT}/src/shared/dk2_data/TextureCache.cpp
    ${REPO_ROOT}/src/shared/dk2_render/NativeLighting.cpp
    ${REPO_ROOT}/src/shared/dk2_render/TerrainBackdrop.cpp)
target_include_directories(dk2_render_lighting PUBLIC "${REPO_ROOT}/src" "${REPO_ROOT}/src/shared")
target_link_libraries(dk2_render_lighting PUBLIC native_texture_entry)
if(NOT EMSCRIPTEN)  # the engine's pool (dk2_jobs/JobPool.h); the page has no threads
    find_package(Threads REQUIRED)
    target_link_libraries(dk2_render_lighting PUBLIC Threads::Threads)
endif()
target_compile_options(dk2_render_lighting PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
option(DK2_RENDER_LIGHTING_BUILD_CHECK "Build the lighting/terrain-bank self-check" OFF)
if(DK2_RENDER_LIGHTING_BUILD_CHECK)
    add_executable(native_lighting_check "${REPO_ROOT}/tests/native_lighting/check.cpp")
    target_link_libraries(native_lighting_check PRIVATE dk2_render_lighting)
    target_compile_options(native_lighting_check PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
endif()

# Native game core: original data readers (dk2_data) and the game world
# (dk2_game). Portable, no Scene dependency. See docs/ARCHITECTURE.md.
add_library(dk2_game_core STATIC
    ${REPO_ROOT}/src/shared/dk2_data/Kwd.cpp
    ${REPO_ROOT}/src/shared/dk2_data/Definitions.cpp
    ${REPO_ROOT}/src/shared/dk2_data/Level.cpp
    ${REPO_ROOT}/src/shared/dk2_data/Triggers.cpp
    ${REPO_ROOT}/src/shared/dk2_data/Variables.cpp
    ${REPO_ROOT}/src/shared/dk2_data/Text.cpp
    ${REPO_ROOT}/src/shared/dk2_data/Movie.cpp
    ${REPO_ROOT}/src/shared/dk2_data/DataFiles.cpp
    ${REPO_ROOT}/src/shared/dk2_data/Sound.cpp
    ${REPO_ROOT}/src/shared/dk2_game/World.cpp
    ${REPO_ROOT}/src/shared/dk2_game/Pathfinding.cpp
    ${REPO_ROOT}/src/shared/dk2_game/Navigation.cpp
    ${REPO_ROOT}/src/shared/dk2_game/Simulation.cpp
    ${REPO_ROOT}/src/shared/dk2_game/SimulationSnapshot.cpp
    ${REPO_ROOT}/src/shared/dk2_game/PlayerMessages.cpp
    ${REPO_ROOT}/src/shared/dk2_game/Balance.cpp
    ${REPO_ROOT}/src/shared/dk2_game/CreatureStats.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Combat.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Creatures.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Economy.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Hand.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Hatchery.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Wildlife.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Heroes.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Triggers.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Movement.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Wander.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Needs.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Auras.cpp
    ${REPO_ROOT}/src/shared/dk2_game/ModDefinitions.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Work.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Workers.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Mana.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Spells.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Shots.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/ComputerKeeper.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Heart.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Reaper.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Visibility.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Portals.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Temple.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Crypt.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Defeated.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Workshop.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Defences.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Angry.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Specials.cpp
    ${REPO_ROOT}/src/shared/dk2_game/systems/Debug.cpp)
target_include_directories(dk2_game_core PUBLIC "${REPO_ROOT}/src/shared")
target_compile_options(dk2_game_core PRIVATE -Wall -Wextra -Werror -ffp-contract=off)  # the same arithmetic on every CPU (ARM fuses multiply-adds by default)
if(NOT EMSCRIPTEN)  # the simulation's parallel phases run on the engine's pool
    target_link_libraries(dk2_game_core PUBLIC Threads::Threads)
endif()
# Asset decoders for game-core apps (WAD members, KMF materials, animated
# frames), without the old Scene's preparation libraries.
add_library(dk2_assets STATIC
    ${REPO_ROOT}/src/shared/dk2_archive/WadMember2048.cpp
    ${REPO_ROOT}/src/shared/dk2_mesh/KmfMaterial2048.cpp
    ${REPO_ROOT}/src/shared/dk2_mesh/KmfStatic2048.cpp
    ${REPO_ROOT}/src/shared/dk2_mesh/KmfModel.cpp
    ${REPO_ROOT}/src/shared/dk2_mesh/AnimatedKmfFrame.cpp)
target_include_directories(dk2_assets PUBLIC "${REPO_ROOT}/src/shared")
target_compile_options(dk2_assets PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
if(NOT EMSCRIPTEN)  # WebAssembly has round-to-nearest only: nothing for the flag to keep
    target_compile_options(dk2_assets PRIVATE -frounding-math)
endif()


# Frontend shared by native apps: render layer, scene lighting, terrain
# backdrop, camera, selection, input and the layered render config.
add_library(native_frontend STATIC "${REPO_ROOT}/src/native_frontend/NativeRenderConfig.cpp")
target_include_directories(native_frontend PUBLIC "${REPO_ROOT}/src" "${REPO_ROOT}/src/shared")
target_include_directories(native_frontend SYSTEM PUBLIC "${REPO_ROOT}/libs/Toml11-4.4.0")
target_link_libraries(native_frontend PUBLIC dk2_render_lighting)
target_compile_options(native_frontend PRIVATE -Wall -Wextra -Werror)

# The interface (src/shared/dk2_ui): input, gestures, immediate-mode widgets
# and the draw list the platform renderer draws over the frame. Portable.
add_library(dk2_ui STATIC
    ${REPO_ROOT}/src/shared/dk2_ui/Input.cpp
    ${REPO_ROOT}/src/shared/dk2_ui/Ui.cpp
    ${REPO_ROOT}/src/shared/dk2_ui/Widgets.cpp)
target_include_directories(dk2_ui PUBLIC "${REPO_ROOT}/src/shared")
target_link_libraries(dk2_ui PUBLIC dk2_game_core)
target_compile_options(dk2_ui PRIVATE -Wall -Wextra -Werror)
