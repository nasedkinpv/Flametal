# Following a tick through Flametal

[Build](BUILDING.md) · [Contribute](../CONTRIBUTING.md) · [Change rules without C++](../mods/README.md)

The canonical dungeon is [World](../src/shared/dk2_game/World.h). A headless test,
a network peer and a rendered game all advance that same type. The host supplies
input and draws a view; it does not decide who gets the next job.

## From a tagged wall to an imp at work

1. [GameSession](../src/native_game/GameSession.cpp) turns a gesture into a game command.
   Camera and hover belong to the player. A map target, not a screen coordinate,
   is what the simulation needs.
2. [Simulation](../src/shared/dk2_game/Simulation.cpp) checks whether the tile can be
   tagged, changes the tag and wakes workers. Search for `wakeWorkers` and then
   `runWorkers` to see where input ends and the tick takes over.
3. [Workers](../src/shared/dk2_game/systems/Workers.cpp) chooses work against the
   current dungeon, including reachability and reservations.
   [WorkerPriorities](../src/shared/dk2_game/WorkerPriorities.h) and the
   [Imp triage example](../mods/imp-triage/README.md) distinguish an ordinary drop
   from an idle search. A preference is not a command to abandon a job.
4. The session reads the resulting world for its interface, sounds and draw commands.
   The [shared player loop](../src/native_host/HostPlayer.h) runs on both hosts.

To change a job's eligibility, start in the simulation. To change which tile the mouse
hits, start in the session and [map picking test](../tests/session/map_pick.cpp).
To give dropped imps a different preference, start with TOML.

## Where things live

| Question | Entry point |
|---|---|
| How are levels and definitions decoded? | [dk2_data](../src/shared/dk2_data/), [archive](../src/shared/dk2_archive/), [mesh](../src/shared/dk2_mesh/), [texture](../src/shared/dk2_texture/) |
| Who owns the rules? | [World and Simulation](../src/shared/dk2_game/), [systems](../src/shared/dk2_game/systems/), [mod definitions](../src/shared/dk2_game/ModDefinitions.cpp) |
| What is saved or shared between peers? | [Snapshots](../src/shared/dk2_game/SimulationSnapshot.cpp), [lockstep](../src/shared/dk2_net/) |
| Where does a view come from? | [Session](../src/native_game/), [camera and configuration](../src/native_frontend/), [UI](../src/shared/dk2_ui/), [render commands](../src/shared/dk2_render/) |
| Where can I test a change? | [Core](../tests/game_core/), [session](../tests/session/), [UI](../tests/ui/), [map round trip](../tools/dk2map/test.py) |

## Native policy

Distinguish a value read from a level, a rule supported by original behavior,
and an engine choice. Mark the last one `NATIVE POLICY` near the decision. Describe
unfinished branches as such. [Balance](../src/shared/dk2_game/Balance.cpp) is a
useful example: a rate per original turn is not a rate per simulation tick.
The original logic uses four turns per second; the engine advances at 20 Hz.

Lockstep sends commands, not pictures. Keep iteration and tie-breaking stable;
use the engine's [random stream](../src/shared/dk2_game/Random.h) and
[deterministic math](../src/shared/dk2_game/DetMath.h). A worker thread's completion
order, wall clock or render frame rate must not decide the outcome. When adding
persistent state, check snapshot restore and the next tick, not just the first frame.

## Rendering

[Metal 4](../src/native_host/HostRenderer.mm) and [WebGPU](../src/native_host_webgpu/WebGpuCore.cpp)
consume the same scene. Compare [Metal shaders](../src/native_host/HostShaders.metal)
with [WGSL](../src/native_host_webgpu/WebGpuShaders.wgsl) when changing a material.
Metal can trace shadows on supported hardware (M3 / A17 Pro generation or newer).
The fallback projects creature shadows and uses solid map blocks for wall shadows;
doors, pillars and furniture do not cast the same shadows there. WebGPU uses the
fallback and lacks the Metal relief-map disk cache.

## What the tests establish

- **Data:** the loader accepts all 220 stock levels. That does not test their balance.
- **Campaign:** automated play reaches a win in Levels 1–3. A trigger test for a later
  level cannot prove that a player can satisfy all its conditions in a normal game.
- **Rules:** tests cover individual mechanics. Creature choices, keeper AI and timing
  are still being compared. A deterministic mismatch is useful even if it looks small.
- **Presentation:** a headless session does not verify pixels, sound quality, movies
  or end screens. Report which host you used and the camera position.
