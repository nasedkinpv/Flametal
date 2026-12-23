# Flametal maps: from ASCII to the game

A skirmish map is one editable TOML file: a grid of characters, a legend, the keepers, their
starting creatures and portal pools. `tools/dk2map` compiles it into the six level files the
game reads and checks them with the real engine. No Windows editor, Wine or Python packages.

To just play one: turn on **The Velvet Aqueduct** in Options and mods (it turns on Bathhouse
and Strip Club, which it needs) and pick `VelvetAqueduct` on the Skirmish tab.
[The level and its launch command](../mods/velvet-aqueduct/README.md).

## A new map in five minutes

1. From the checkout root with Python 3.11+, CMake 3.25+ and a C++17 compiler, build
   just the tools (or follow the [full build guide](BUILDING.md) to play):

   ```sh
   cmake -S src/native_game -B build/native-game-release -DCMAKE_BUILD_TYPE=Release
   cmake --build build/native-game-release --target dk2map_native dgen_layout game_ai_match -j4
   export GAME="/path/to/Dungeon Keeper 2"
   python3 tools/dk2map/dk2map.py check tools/dk2map/examples/Duel.toml --game "$GAME"
   ```

   `GAME` is the root of your read-only DK2 installation, not its Maps folder.

2. Start from the smallest example, [`tools/dk2map/examples/Duel.toml`](../tools/dk2map/examples/Duel.toml)
   (33x21, two keepers, a portal between them), or the large one,
   [`VelvetAqueduct.toml`](../mods/velvet-aqueduct/source/VelvetAqueduct.toml). Copy it
   into your mod's `source/`, set `name = "MyMap"`, redraw `grid`, adjust the legend and creatures.

   ```sh
   mkdir -p mods/my-map/source mods/my-map/Data/editor
   cp tools/dk2map/examples/Duel.toml mods/my-map/source/MyMap.toml
   ```

3. Check it while you draw (a second, prints what is wrong and where):

   ```sh
   python3 tools/dk2map/dk2map.py check mods/my-map/source/MyMap.toml --game "$GAME"
   ```

   With rooms from content mods, add each one, in play order: `--mod mods/bathhouse --mod mods/stripclub`.
   Names come from your game's banks and those mods; list them with
   `build/native-game-release/dk2map_native banks "$GAME" mods/bathhouse`.

4. Build into the mod (the output directory must not exist yet; nothing is overwritten):

   ```sh
   python3 tools/dk2map/dk2map.py build mods/my-map/source/MyMap.toml --game "$GAME" --out mods/my-map/Data/editor/maps
   ```

   and give the mod a `mod.toml`:

   ```toml
   title = "My Map"
   description = "What the player does there."
   kind = "maps"
   # requires = ["bathhouse"]  # only for a map using that room
   ```

   To rebuild, build into a new directory (`.cache/dk2map/review`), compare
   (`diff -qr mods/my-map/Data/editor/maps .cache/dk2map/review`) and replace the old one.

5. Play: turn the mod on in Options and mods, then Skirmish -> `MyMap`. After a Mac build:

   ```sh
   python3 tools/native/run_level.py --game "$GAME" --level MyMap --skirmish --computer 4 --mod my-map
   ```

   To share it, include the manifest, the source TOML and all six generated files. List required mods and their versions. Never bundle data from the original game.

## Generated maps

A large map is best made by a generator script in the mod's `source/` (`make.py`) that writes the
TOML. `tools/dk2map/layout.py` takes its skeleton from Adrian Kulawik's BSP dungeon generator
(`libs/dgen-8dfa5d2`, MIT; the `dgen_layout` tool, built by `tools/native/build.zsh`) and dresses
it in the style of the game's own maps. The rules come from measuring them:
`tools/dk2map/study.py GAME` reports what each shipped or custom map is made of, and
`study.py GAME --png LEVEL OUT.png` draws one.

What 29 multiplayer and 50 custom maps for two or more keepers are made of (median share of the
map; the 25th-75th percentile in brackets):

| | multiplayer | custom (Whynots) |
|---|---|---|
| rock | 48% (38-53) | 45% (31-53) |
| undiggable rock | 22% (15-28) | 18% (12-24) |
| gold | 4.2% (3.2-4.8) | 3.9% (2.3-5.9) |
| water / lava | 0 / 0% (up to 10 / 6) | 4.8 / 2.6% |
| dug (dirt path) | 1.5% (0.3-4.1) | 1.1% |
| rooms | 3.2% | 6.1% |
| gold within 15 tiles of a heart | 30 tiles | 8 tiles |
| a liquid spanning most of the map | 10 of 29 | 12 of 50 |

The rules (`layout.py`):

- **Chambers in the undiggable** (`Map.chambers`). Undiggable rock is the ground; each generator
  room becomes a rounded chamber of rock (a site), each generator path a neck of rock two or
  three tiles wide - gold now and then, dug rarely. Hardly anything is dug before play.
- **Mirrored for fairness** (`Map.mirror_x`, `Map.seam_necks`): the left half is made, then
  reflected with the keepers' ground and creatures swapped to the other side.
- **A home cavern** (`Map.chamber`, `Map.heart`): a keeper starts with its heart and one tile of
  claimed floor round it in a chamber of rock with gold seams in its walls - no rooms.
- **A site holds one thing; near things first.** Sites are handed out by digging distance from
  each heart (`Map.dig_measure`, `Map.nearest`): a portal, gold seams and a weak neutral close,
  hero posts and rooms (5x5, a temple 7x7, each with a tile of dug ground round it) further,
  secrets walled in undiggable rock (`Map.secret`) far.
- **Landscape before rooms.** Rooms are few - a portal, a den, a library, a hero post a side, a
  handful of walled secrets (each with one diggable tile in its undiggable wall). Every other
  chamber is landscape (`Map.details`): gold seams curving along its wall (`Map.vein`), a pond
  round an island (`Map.pond`), a lava pocket, a mana vault, now and then a small cave with a
  creature.
- **Eternal gold is rare** (`Map.eternal_gold`): gems (gold that never runs out) only as one seam
  a side, always reachable by digging, kept by heroes on a ledge beside it - or open, further off.
- **Diggers far away** (`Map.keep_diggers_away`): no tunnelling hero (a dwarf) within 80 tiles of
  digging of any heart, no hero at all within 40 - a near cave holds a neutral to win instead.
- **Seas and rivers** (`Map.sea`, `Map.river`): a sea floods the undiggable round a group of
  chambers, which become islands joined by their necks; a river of water or lava winds across
  the map, with stone bridges where it passes through a chamber.

- **High roads** (`Map.high_road`): the cheapest way between two enemy hearts is dug, with a
  stone bridge where it crosses water or lava, but for a plug of rock at each end. Without it no
  computer keeper attacks: it will not dig more than 40 tiles to reach an enemy.
- **Guards stand.** A hero on the map stands guard (the compiler's default objective); a hero
  with no objective would march on the nearest heart.
- **An enemy that lives.** A computer keeper with a big court needs a lair, a hatchery and a
  treasury to start with, or wages break it; forts near it are its own garrison, not heroes,
  who would fight it for nobody.

**Play it through before calling it done.** `game_ai_match` plays a mod map with computers in
every seat; the strongest (Master, `--ai-level 0`) in your seat should win on several seeds:

```sh
build/native-game-release/game_ai_match "$GAME" --level Kingsdeep --mod mods/bathhouse --mod mods/stripclub \
    --mod mods/kingsdeep --ai-level 0 --teams 3+4 --minutes 240 --seed 7
```

The last line (`AI_MATCH {...}`) has the winner and each keeper's first attack, kills and
losses; the report above it each keeper's rooms, research, what held its attacks (`attack held:
levels / few / no way`) and what its imps did (`--trace-workers all`). Kingsdeep and the Velvet
Aqueduct are each won by Master in seat 3 on seeds 1, 7, 13 and 21.

`tools/dk2map/preview.py MAP.toml OUT.png` draws the plan before building.
`mods/kingsdeep/source/make.py` and `mods/velvet-aqueduct/source/make.py` are the two examples;
the seed at their top gives another map by the same rules.

## The format, `flametal-skirmish-1`

| TOML key | Meaning |
| --- | --- |
| `name`, `format` | A unique file name (an ASCII letter, then letters, digits, `_`, `-`) and the version string. |
| `keepers` | 2-4 pairs `["ASCII name", starting gold]`. The first is player 3 (the human), the rest 4, 5, 6. Player 1 is the heroes, 2 neutral. |
| `grid`, `[legend]` | A rectangle of 7..255 cells each way, `(0,0)` top left, x east, y south. Every printable ASCII character but space stands for `["exact terrain name", owner]`. The outer frame is `Edge of Map`; diggable rock is `Rock`, undiggable `Impenetrable Rock`. A room is its terrain (`Lair`, `Library`, a mod's `Bathhouse`) with its owner. |
| `spawns` | `["creature", owner, x, y, level 1..10]`, for a hero (owner 1) optionally a sixth: `"guard"` (stands where it is, the default), `"explore"` (wanders the neutral ground) or `"attack"` (marches on the strongest keeper's heart). Every keeper needs its own imp and a solid 5x5 Dungeon Heart; give it a lair, food, gold and a portal for a normal start. Neutral creatures (owner 2) join whoever reaches them; heroes (owner 1) fight everyone. |
| `pools` | Optional `["creature", keeper, count]`: who may come through that keeper's portal. The game's own attraction rules apply. |
| `route` | Optional lists of `[x,y]` waypoints. Each pair of neighbours must be joined by a walk **on the map as drawn**, for a walker that neither swims nor stands fire. Mark a heart's entrance, not its solid core. |

Every level key, the grid too, comes **before** the `[legend]` header. Unknown keys, characters
or names are errors. This is a skirmish format, not an importer of DK2Mapper maps: there are no
campaign triggers, hero parties, traps, doors, objects, or bridges over a chosen liquid. Need
one? Extend the format and its test (`tools/dk2map/test.py`), do not leave a section silently empty.

The skirmish rules decide the end: the last side standing wins. Allies are set in the
skirmish set-up (each keeper's team); a map does not preset them yet.

## What the check proves

`check` and `build` compile the same six files into a temporary directory, read them with
`LevelData`, make an ordinary `World` and run the `Simulation`: one tick by default. For rooms
in use, run `--ticks 12000` (10 game minutes at 20 ticks a second): `visitors` counts the
distinct creatures of a keeper that began a visit to the room, not the ones that only set out.
One simulation proves no balance. For the look, `run_level.py --snapshot --look X Y` with the
same mods.

Original terrain stays numeric. A mod's terrain is named: the compiler adds an `FTNM` section
to `Map.kld` (u32 count; then per entry a u8 local slot and a 32-byte ASCII name), and the game
binds the name to the live bank **after** the mods load. Without the mod the level refuses to
load, naming what is missing, rather than drawing some other room. This is a Flametal
extension; the six files are not meant for, nor checked with, the original executable.

The shipped example's regression check: `python3 tools/dk2map/test.py "$GAME"`. It compares
the six files byte for byte, the type and place of the three mod rooms in both load orders,
the refusal without each dependency and the refusal on a broken route.

Historical references: the [DK2Mapper](https://www.killerbeesoftware.com/dk2/) and
[NovFR's editor with sources](https://github.com/NovFR/DK2-Map-Editor). This path needs none of
their code, binaries, level data or reverse engineering of the original editor.
