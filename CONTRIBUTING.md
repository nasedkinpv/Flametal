# Help preserve Dungeon Keeper II

A single reproducible discrepancy is useful. So is a playable map, a clearly
licensed model or a test that lets us tell two rules apart. You do not need
to understand both renderers to work on the game.

## Pick a first contribution

| Interest | Small first result |
|---|---|
| Playtesting | Try one campaign level beyond Level3. Report the first objective that stalls, with the preceding actions. |
| Modding | Change [worker priorities](mods/imp-triage/README.md) or draw a [skirmish](docs/MAPS.md). Include a short way to verify the difference. |
| Simulation | Reproduce a worker, room or combat decision in [a core check](tests/game_core/). Mark which part is observed and which part is proposed. |
| Rendering | Compare the same scene and camera on two hosts. Name the GPU, shadow path, mods and build. |
| Portability | Test a Windows build from launch to Level1. Include the first error or the last working step. |

## Before you write code

Read [how a tick works](docs/ARCHITECTURE.md) and [build the checks](docs/BUILDING.md).
Keep one change per pull request. For a large behavior change, describe the expected
rule and a small reproducer before rewriting the system. Keep new game state in
World. Do not make a renderer, menu or mod tool simulate a second version of it.

## Verify a change

Run from the checkout root. The [first check](docs/BUILDING.md#first-check-without-the-game)
does not require original game data. The remaining commands use your own installation
in `GAME`; compile just the targets relevant to the change.

```sh
B=build/native-game-release
cmake --build "$B" --target game_core_check session_check game_ai_match -j4
"$B/game_core_check" "$GAME" --group rooms
"$B/game_core_check" "$GAME"
"$B/session_check" "$GAME" config/native-render.toml
"$B/game_ai_match" "$GAME" --level Small --minutes 5 --seed 1 --hash-every 60
```

For a simulation refactor, compare the `HASH` lines with the same seed and build
settings before and after. If rules changed, explain any expected divergence.
For multiplayer or session changes, also run:

```sh
cmake --build "$B" --target net_check net_session_check -j4
"$B/net_check" "$GAME"
"$B/net_session_check" "$GAME" config/native-render.toml mods
```

For mod or map work see [the mod reference](mods/README.md). Test a new game with
only the declared dependencies. Include the editable source, asset credits, exact
load order and a playtest note. Regenerate [the catalog](mods/CATALOG.md) with
`python3 tools/mods_list.py`. Do not run unfamiliar generator scripts just to inspect a mod.

## What to share

- Include platform, revision, game edition, level, exact steps, expected and actual
  results, and tests run. Say what is untested. Trim logs and remove personal paths.
- Keep commercial data, executables, extracted art, proprietary code, original
  saves and third-party packs out of submissions. Use a small map you wrote.
- Credit outside work and specify the distribution terms and changes. Read
  [LICENSE](LICENSE), [NOTICE](NOTICE) and [model credits](mods/plague-doctor/CREDITS.md)
  before adding assets. Only submit work you are entitled to share.
- Do not post credentials or security-sensitive details in a public report.
