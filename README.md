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

<!-- mods:begin - written by tools/mods_list.py from the mods' mod.toml; do not edit here -->

The mods of the development version; \* marks those not in v0.3.5 yet.

**Look and models**

- **Classic fog** - The fog of war as the original draws it: plain rock over everything unexplored.
- **Creature glow** - Fireflies light the floor under them; the elite Firefly glows violet, the Fairy a pale blue.
- **Depths** - A dark dungeon in dense fog: warm light from lava and torches, cold deep water.
- **Modern Bile Demon**\* - The game's own Bile Demon drawn by a modern skinned model of our own, the Horned Warlord of the Iron Maw.
- **Modern Dark Elf**\* - The game's own Dark Elf drawn by a modern skinned model of our own, the Verdant Elven Sentinel.
- **Modern Fairy**\* - The game's own Fairy drawn by a modern skinned model of our own, the Emerald Moon Fairy.
- **Modern Horned Reaper**\* - The game's own Horned Reaper drawn by a modern skinned model of our own, the Infernal Reaper, moving by its own seventeen clips.
- **Modern Mistress**\* - The game's own Mistress drawn by a modern skinned model of our own, the Obsidian Valkyrie.
- **Relief** - Stone, gold and gems, brick and floors catch the light.
- **Torchlight** - A darker dungeon and a warmer, wider hand light.

**New creatures, rooms and sides**

- **Bathhouse** - A new room, a Roman bath: creatures come to soak, mend and calm down - and grow sour without one.
- **Dragon**\* - A new creature with a model of its own, after Dungeon Keeper's Dragon.
- **Fire Goblin** - A new creature: a tougher Goblin that spits fire from level 3.
- **Hero Keeper** - A side for skirmish: a keeper of the heroes.
- **Overseer** - A new creature: a Mistress who drives those near her - they work 40% faster and grow sour.
- **Plague Doctor**\* - A new creature with a model of its own: a plague doctor who poisons foes, heals friends and studies the dead.
- **Strip Club** - A new room: a velvet club with a bar and a dancer's pole.

**Rules**

- **Bigger Portals** - Portals bring twice the creatures: 30 for the first, 10 for each more (the game's: 15 and 5).
- **Debug panel** - A Debug tab in the panel for testing mods: spawn any creature, gold, full mana, levels, the whole map.
- **Habits** - Every kind has a comfort of its own: a craft it enjoys or a room it visits.
- **Imp triage** - Free workers rescue the living, dig, then move corpses.
- **Swift shots** - Fireballs, arrows and knives fly twice as fast and hit a little wider.

**Computer keepers**

- **Fiercer keepers** - Computer keepers attack sooner and more often in skirmish.

**Maps**

- **Kingsdeep** - A long skirmish for you and one ally.
- **Relief Gallery** - A small level for looking at the relief mod.
- **The Velvet Aqueduct** - A three-keeper skirmish in the rock: three hearts, a 5x5 bath of yours, everything else dug and built.

**The original's bugs**

- **Original quirks** - Brings back four bugs of the original: web speed, backstab angle, Workshop slot, blast damage.

<!-- mods:end -->

Bugs of the original that we found are fixed by default; `original-quirks` brings four of them back.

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
