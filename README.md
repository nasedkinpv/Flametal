# Flametal

![A keeper's dungeon: rooms, the heart and the control panel](screenshots/dungeon.jpg)

> **This is a tech demo for now, not a finished game.** The original's levels run from your own copy and much
> of the game works, but parts are missing or are first passes, and there are bugs.

A native engine for **Dungeon Keeper II** that plays from your own copy of the game: the original's
levels, creatures, rooms, spells and computer keepers, run by a new game core and drawn by a modern
renderer — no Wine, no original executable.

**You need your own copy of Dungeon Keeper 2** (GOG 1.7 recommended). No game files are included.
On the first start Flametal finds your copy (GOG, Steam, Wine/CrossOver/Lutris installs) or asks
for its folder — the one with `Data` in it — and remembers it. The game's files are only read.

## Platforms

| Platform | Renderer | Status |
|---|---|---|
| macOS 26, Apple silicon | Metal 4 (ray-traced shadows on M3 and later) | plays |
| iPadOS 26 | Metal 4 | plays; not distributed here yet |
| Linux x86_64 and arm64 (Asahi on Apple silicon too) | WebGPU over Vulkan (SDL3) | plays |
| Windows 10+ x86_64 | WebGPU over D3D12/Vulkan (SDL3) | builds; not yet tested |
| Browser | WebGPU (Chrome, Edge) | plays; HD textures from your own pack |

**Play in the browser:** https://nasedkinpv.github.io/Flametal/ (Chrome or Edge, with WebGPU).
Downloads for macOS, Linux and Windows are on the [Releases](../../releases) page.

## What the new engine brings

The original came out in 1999, written for Direct3D of its day and one CPU core. Flametal is not a
wrapper or a patch on it: the game core and the renderers are new native code for current platforms -
Metal 4 on Apple, Vulkan and Direct3D 12 through WebGPU on Linux and Windows, WebAssembly and WebGPU in
the browser. What that gives, as measured on our machines:

- **Any resolution and refresh rate.** Not bound to the original's display modes, sharp at Retina and 4K;
  an ordinary level runs at about 270 frames a second on an Apple M4 with 1 ms of CPU a frame.
- **Creatures drawn by the GPU.** Their animations are uploaded once and posed on the graphics card,
  their moves blend into each other, and their shadows are drawn there too: 300 creatures in view add
  about 0.75 ms of CPU a frame on the Mac with ray-traced shadows (5 ms before).
- **The dungeon kept on the GPU.** The map is sent to the graphics card once and only what changes is
  sent again; lighting is worked out again only where something moved. A whole level in view in the
  browser went from 34 ms to 7.5 ms a frame.
- **Several CPU cores.** Lighting, texture decoding and parts of the simulation run on all cores, with
  results that do not depend on how many there are.
- **Big fights.** A thousand creatures fighting, digging and wandering cost about 1.4-2 ms of a game
  tick that has 50 ms to spare.
- **The same game everywhere.** The simulation gives identical results, bit for bit, on Apple silicon,
  x86 and ARM Linux - which is what makes the next point possible.
- **Network play for two to four keepers.** Only orders travel; every tick each side checks it still
  plays the same game. Hours across a Mac and two Linux machines without a difference. Pause, saves,
  rejoining after a dropped link, and the computer taking over for a player who leaves.
- **The original's look and rules where they are known.** The front end's 3D hall and campaign map,
  the original's camera flights and its game rules as decoded from it; where we changed a rule, the
  code says so.

## Graphics

The original's own art, models and animations are the source; on top of them:

- **HD texture packs.** Any texture can be replaced by a picture of any size, by name - from a pack or
  from a mod.
- **Relief and gloss.** A normal map is made from each wall, floor, gold and gem texture as it loads
  (or shipped beside it), so the stone's bumps and seams catch the torchlight, crevices go darker and
  gold and gems shine with a metal highlight. Strength, gloss and which textures take it are settings.
- **Every light counts.** Torches, lava, lit floors, spells and the keeper's hand each light what is
  near them, in their own colour; shadows are ray-traced on Apple M3 and later and drawn the original
  way, per light, everywhere else.
- **Living liquids and fog.** Lava glows in its cracks and cools to a crust at its banks, water foams
  where it meets the shore; the fog of war drifts as mist (or looks as the original's, with a mod).
- **Smooth motion.** Creatures blend from one move into the next instead of cutting, and a creature
  in the hand hangs from the fingers at any zoom.
- **Bloom and a sharp interface.** Light blooms softly; the interface and text are drawn at the
  screen's own resolution.

### In the dungeon

| | |
|---|---|
| ![Imps digging gold](screenshots/digging.jpg)<br>Imps digging gold | ![The Bathhouse, a room added by a mod](screenshots/bathhouse.jpg)<br>The Bathhouse, a room added by a mod |
| ![Its water and fountain up close](screenshots/bathhouse-fountain.jpg)<br>Its water and fountain up close | ![The club, another room added by a mod](screenshots/club.jpg)<br>The club, another room added by a mod |

## Mods

Flametal is built to be changed without touching its code. A mod is a folder; the player switches mods
on and orders them in Options → Mods, a save remembers the ones that shape the game, and in a network
game the host's mods rule.

- **Look** (`render.toml`): lights, colours, fog, relief, liquids, effects, sound.
- **Rules** (`game.toml`): every creature's, room's, spell's and trap's numbers, and new ones - creatures,
  rooms with their own furniture, doors, traps, terrain, keeper factions.
- **Art**: replacement and new textures, meshes (with a converter for the original's format), and
  skinned glTF models with their own animations.
- **Interface**: tabs and buttons of the control panel.
- **Maps**: new skirmish levels.

It ships with examples of each: new rooms (a Roman bath, a velvet club), new creatures (a fire-spitting
Goblin, a towering Overseer, a clay golem with a model of its own), a keeper of the heroes, two
skirmish maps, looks (Relief, Depths, Torchlight, Glow, the classic fog), balance changes, a fiercer
computer opponent and a Debug panel for testing. Bugs of the original that we found are fixed by default;
the `original-quirks` mod brings them back for those who want the game exactly as it was.

### Modern creature models

The game's own creatures (and new ones) can be drawn by skinned models with their own animations; each is a mod.

| | |
|---|---|
| ![Mistress and Fairy](screenshots/mistress-fairy.jpg)<br>Mistress and Fairy | ![Dark Elf](screenshots/dark-elf.jpg)<br>Dark Elf |
| ![Dragon, a new creature](screenshots/dragon.jpg)<br>Dragon, a new creature | ![Mistress and Bile Demons, seen from a possessed Dark Elf](screenshots/possession-mistress-bile-demons.jpg)<br>Mistress and Bile Demons, seen from a possessed Dark Elf |
| ![The torture chamber](screenshots/torture-chamber.jpg)<br>The torture chamber | ![A Fairy on the wheel](screenshots/torture-chamber-fairy.jpg)<br>A Fairy on the wheel |

![A Mistress on the wheel, seen from a possessed Fairy](screenshots/torture-chamber-mistress.jpg)

Screenshots are from the development build on an iPad, with mods on. The modern creature models in them are not in the latest release (v0.3.5) yet.

## Status

Flametal is a tech demo for now: an independent engine compatible with user-supplied DK2 data. Much of the game is
implemented as first passes checked against the original's data and behaviour; it is not yet a
complete or exact reproduction of Dungeon Keeper II.

## Sources and license

Developed in a separate repository; the releases here are built from it.
Flametal's own code and content are licensed under the Apache License 2.0 ([LICENSE](LICENSE)).
Dungeon Keeper II is copyright Electronic Arts; this project grants no rights to the game.

## Credits

Flametal grew out of DiaLight's [Flame](https://github.com/DiaLight/Flame), a decompilation and patch layer for the original game.
