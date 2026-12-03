# Flametal

A native engine for **Dungeon Keeper II**. It plays the original's levels, creatures, rooms, spells and
computer keepers from your own copy of the game, with a new game core and a modern renderer. No Wine,
no original executable.

![A keeper's dungeon: rooms, the heart and the control panel](screenshots/dungeon.jpg)

> **This is a tech demo for now, not a finished game.** It is an independent engine, not
> affiliated with or endorsed by Electronic Arts, and some parts are still to come.

## Play

- **In the browser:** https://nasedkinpv.github.io/Flametal/ (Chrome or Edge, with WebGPU).
- **On macOS, Linux and Windows:** download from the [Releases](../../releases) page.

**You need your own copy of Dungeon Keeper 2** (GOG 1.7 recommended). No game files are included.
On the first start Flametal finds your copy (GOG, Steam, Wine, CrossOver and Lutris installs) or asks for its folder,
the one with `Data` in it, and remembers it. The game's files are only read.

| Platform | Renderer | Status |
|---|---|---|
| macOS 26, Apple silicon | Metal 4, ray-traced shadows on M3 and later | plays |
| iPadOS 26 | Metal 4 | plays; not distributed here yet |
| Linux x86_64 and arm64 (Asahi too) | WebGPU over Vulkan | plays |
| Windows 10 and 11, x86_64 | WebGPU over Direct3D 12 or Vulkan | builds; not yet tested |
| Browser | WebGPU | plays in Chrome and Edge; no network game |

## In the dungeon

<p align="center">
<img src="screenshots/digging.jpg" width="360" alt="Imps digging gold">
<img src="screenshots/bathhouse.jpg" width="360" alt="The Bathhouse, a room added by a mod">
<br><em>Imps digging gold. The Bathhouse, a room added by a mod.</em>
</p>

<p align="center">
<img src="screenshots/bathhouse-fountain.jpg" width="360" alt="The Bathhouse's water and fountain up close">
<img src="screenshots/club.jpg" width="360" alt="The Strip Club, another room added by a mod">
<br><em>The Bathhouse's water and fountain up close. The Strip Club, another room added by a mod.</em>
</p>

<p align="center">
<img src="screenshots/bathhouse-pool.jpg" width="360" alt="The Bathhouse from above: its pool and fountain, a Bile Demon, a Salamander, a Mistress and a Fairy">
<img src="screenshots/strip-club-dance.webp" width="360" alt="The Mistress dancing at the Strip Club's pole">
<br><em>The Bathhouse from above. The Mistress at the Strip Club's pole.</em>
</p>

The pictures on this page are from the development build on an iPad and a Mac, with mods on. Those from
the Mac are made by a tool, the same frame each time, with an HD texture pack, which a release does not
carry: without one the game's own textures are drawn.

## What the engine does

The original came out in 1999, written for the Direct3D of its day and one CPU core. Flametal is not a
wrapper or a patch on it. The game core and the renderers are new code: Metal 4 on Apple, WebGPU on
Linux, Windows and in the browser.

**The game**

- **The original's rules, as decoded from it.** Where we changed a rule, the code says so. Bugs of the
  original that we found are fixed; a mod brings four of them back.
- **The original's front end.** Its 3D menu hall, the campaign map on the table, its camera flights.
- **Network play for two to four keepers.** Only orders travel, and every tick each side checks that it
  still plays the same game. Played for hours across a Mac and two Linux machines without a difference.
  Pause, saves, rejoining after a dropped link, and the computer taking over for a player who leaves.
- **The same game everywhere.** The simulation gives identical results, bit for bit, on Apple silicon,
  x86 and ARM Linux, on any number of CPU cores.

**The picture**

- **Any resolution and refresh rate.** The interface and text are drawn at the screen's own resolution.
- **Every light counts.** Torches, lava, spells and the keeper's hand light what is near them, each in
  its own colour. Shadows are ray-traced on Apple M3 and later; everywhere else walls and rock shade the light.
- **Relief and gloss.** A normal map is made from each wall, floor, gold and gem texture as it loads,
  so the stone's seams catch the torchlight and gold shines like metal.
- **HD texture packs.** Any texture can be replaced by a picture of any size, by name.
- **Liquids, fog and bloom.** Lava cools to a crust at its banks, water foams at the shore, the fog of
  war drifts as mist, light blooms softly.
- **Smooth motion.** Creatures blend from one move into the next; the original cuts.

![One pillar three times: no wall shadows, wall shadows, ray traced](screenshots/shadows-detail.jpg)

![A wall of gems without relief and with it](screenshots/relief-detail.jpg)

**The speed**, measured on an Apple M4 unless said otherwise:

- A campaign level in ordinary play runs at 270 frames a second, with 1.0 ms of CPU a frame.
- Creatures are posed and skinned on the graphics card. 300 goblins in view add 0.75 ms of CPU a frame.
- The map is sent to the graphics card once, and lighting is worked out again only where something
  changed. In Chrome a whole level in view takes 7.5 ms a frame.
- A thousand creatures fighting, digging and wandering take about 1.4-2 ms of a game tick that has
  50 ms. Lighting, texture decoding and parts of the simulation run on several cores.

## Mods

Flametal is built to be changed without touching its code. A mod is a folder. You turn mods on and
order them in Options → Mods; a save remembers the ones that shape the game, and in a network game
the host's mods rule.

- **Look** (`render.toml`): lights, colours, fog, relief, liquids, effects.
- **Rules** (`game.toml`): the numbers of every creature, room, spell and trap, and new ones: creatures,
  rooms with their own furniture, doors, traps, terrain, keeper factions.
- **Art**: replacement and new textures, meshes in the original's format (a converter comes with the
  engine), and skinned glTF models with their own animations.
- **Interface**: tabs and buttons of the control panel.
- **Maps**: new skirmish levels.

<!-- mods:begin - written by tools/mods_list.py from the mods' mod.toml; do not edit here -->

The mods of the development version.

| Mod | What it does |
|---|---|
| **Look and models** | |
| Classic fog | The fog of war as the original draws it: plain rock over everything unexplored. |
| Creature glow | Fireflies light the floor under them; the elite Firefly glows violet, the Fairy a pale blue. |
| Depths | A dark dungeon in dense fog: warm light from lava and torches, cold deep water. |
| Modern Bile Demon | The Bile Demon as the Horned Warlord of the Iron Maw, a modern model. |
| Modern Dark Elf | The Dark Elf as the Verdant Elven Sentinel, a modern model. |
| Modern Fairy | The Fairy as the Emerald Moon Fairy, a modern model. |
| Modern Horned Reaper | The Horned Reaper as the Infernal Reaper, a modern model. |
| Modern Mistress | The Mistress as the Obsidian Valkyrie, a modern model. |
| Modern Salamander | The Salamander as the Sunny Scales, a modern model. |
| Relief | Stone, gold and gems, brick and floors catch the light. |
| Torchlight | A darker dungeon and a warmer, wider hand light. |
| **New creatures, rooms and sides** | |
| Bathhouse | A new room, a Roman bath: creatures come to soak, mend and calm down - and grow sour without one. |
| Dragon | A new creature with a model of its own, after Dungeon Keeper's Dragon. |
| Fire Goblin | A new creature: a tougher Goblin that spits fire from level 3. |
| Hero Keeper | A side for skirmish: a keeper of the heroes. |
| Overseer | A new creature: a Mistress who drives those near her - they work 40% faster and grow sour. |
| Plague Doctor | A new creature with a model of its own: a plague doctor who poisons foes, heals friends and studies the dead. |
| Strip Club | A new room: a velvet club with a bar and a dancer's pole. |
| **Rules** | |
| Bigger Portals | Portals bring twice the creatures: 30 for the first, 10 for each more (the game's: 15 and 5). |
| Debug panel | A Debug tab in the panel for testing mods: spawn any creature, gold, full mana, levels, the whole map. |
| Habits | Every kind has a comfort of its own: a craft it enjoys or a room it visits. |
| Imp triage | Free workers rescue the living, dig, then move corpses. |
| Swift shots | Fireballs, arrows and knives fly twice as fast and hit a little wider. |
| **Computer keepers** | |
| Fiercer keepers | Computer keepers attack sooner and more often in skirmish. |
| **Maps** | |
| Kingsdeep | A long skirmish for you and one ally. |
| Relief Gallery | A small level for looking at the relief mod. |
| The Velvet Aqueduct | A three-keeper skirmish in the rock: three hearts, a 5x5 bath of yours, everything else dug and built. |
| **The original's bugs** | |
| Original quirks | Brings back four bugs of the original: web speed, backstab angle, Workshop slot, blast damage. |

<!-- mods:end -->

![One corner of a dungeon in three looks: Default, Torchlight, Depths](screenshots/looks.jpg)

![Without and with Creature glow: the Firefly lights the walls and floor around it violet](screenshots/glow.jpg)

### Modern creature models

A mod can draw a creature of the game, or a new one, with a skinned model that has its own animations.
They are mods, off until you turn them on in Options → Mods; the browser build does not carry them.

![The game's own creatures and our models of them, the same place, light and pose](screenshots/models.jpg)

<p align="center">
<img src="screenshots/horned-reaper-attack.webp" width="360" alt="The Horned Reaper's attack: the original and the modern model">
<img src="screenshots/mistress-dance.webp" width="360" alt="The Mistress's dance: the original and the modern model">
<br><em>The original on the left, the modern model on the right. The Horned Reaper attacks, the Mistress dances.</em>
</p>

![New creatures with models of their own: Dragon, Plague Doctor, Overseer](screenshots/new-creatures.jpg)

![The torture chamber: a Fairy on the wheel, a Mistress beside it](screenshots/torture-chamber.jpg)

<p align="center">
<img src="screenshots/mistress-fairy.jpg" width="360" alt="Mistress and Fairy">
<img src="screenshots/dark-elf.jpg" width="360" alt="Dark Elf">
<br><em>Mistress and Fairy. Dark Elf.</em>
</p>

<p align="center">
<img src="screenshots/dragon.jpg" width="360" alt="Dragon, a new creature">
<img src="screenshots/possession-mistress-bile-demons.jpg" width="360" alt="Mistress and Bile Demons, seen from a possessed Dark Elf">
<br><em>Dragon, a new creature. Mistress and Bile Demons, seen from a possessed Dark Elf.</em>
</p>

<p align="center">
<img src="screenshots/torture-chamber-fairy.jpg" width="360" alt="A Fairy on the wheel">
<img src="screenshots/torture-chamber-mistress.jpg" width="360" alt="A Mistress on the wheel, seen from a possessed Fairy">
<br><em>A Fairy on the wheel. A Mistress on the wheel, seen from a possessed Fairy.</em>
</p>

## License and credits

Flametal is developed in a separate repository; the releases here are built from it. Its own code and
content are licensed under the Apache License 2.0 ([LICENSE](LICENSE)). No game files are shipped: the
pictures above are screenshots.

Dungeon Keeper II is copyright Electronic Arts, and Dungeon Keeper and its emblem are trademarks of
Electronic Arts Inc. Flametal is an independent project, not affiliated with or endorsed by Electronic
Arts, and grants no rights to the game.

Made with love for Dungeon Keeper II and Bullfrog Productions. <3

Flametal grew out of DiaLight's [Flame](https://github.com/DiaLight/Flame), a decompilation and patch
layer for the original game.
