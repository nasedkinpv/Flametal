<p align="center">
  <img src="docs/brand/flametal.svg" width="100%" alt="Flametal">
</p>

<p align="center">
  <strong>A native engine for Dungeon Keeper II</strong><br>
  <a href="https://github.com/nasedkinpv/Flametal/releases">Download</a> ·
  <a href="https://nasedkinpv.github.io/Flametal/">Play in the browser</a> ·
  <a href="#creatures-in-motion">Screenshots</a> ·
  <a href="mods/README.md">Make a mod</a> ·
  <a href="docs/MAPS.md">Draw a map</a> ·
  <a href="docs/BUILDING.md">Build</a> ·
  <a href="CONTRIBUTING.md">Contribute</a>
</p>

<p align="center">
  <a href="https://youtu.be/ksJNaPA8Bw0"><img src="docs/screenshots/trailer.jpg" width="100%" alt="Watch the Flametal trailer on YouTube"></a>
  <br><strong><a href="https://youtu.be/ksJNaPA8Bw0">Watch the trailer</a></strong> (1:26)
  <br><em>The desktop download includes the optional creature models. The HD texture pack is separate.
  Music: <a href="https://archive.org/details/jamendo-316908">"Heimdallr"</a> by Ivan Tregub (BER), <a href="https://creativecommons.org/licenses/by/3.0/">CC BY 3.0</a>, shortened.</em>
</p>

![A keeper's dungeon, with the Dungeon Heart, working rooms and control panel](docs/screenshots/dungeon.jpg)

Flametal is an independent effort to preserve **Dungeon Keeper II** as a game you can play,
study and change. The engine reads your copy of the game and runs the dungeon itself,
from an imp choosing its next wall to two rival keepers fighting over a portal.
No Wine or original executable is involved.

## Play

1. Bring your own **Dungeon Keeper II** installation. GOG 1.7 is the reference version.
2. Pick a [desktop pre-release](https://github.com/nasedkinpv/Flametal/releases) or
   [open the browser build](https://nasedkinpv.github.io/Flametal/) in Chrome with WebGPU.
3. If asked, select the installation folder containing `Data` and `DK2TextureCache`.
   Start with **Level1** or try **Skirmish** against a computer keeper.

The game files are not included. The browser keeps a local copy in site storage.
On desktop, two to four players can also host or join a network game.
[First run, multiplayer and save locations →](docs/PLAYING.md)

**Where it stands.** All 220 stock levels load in the data checks. The first three campaign
levels have end-to-end win tests. The rest of the campaign still needs playthroughs;
some creature and AI decisions differ from the original, and movies and full outcome
screens are missing. [Platforms and known limits →](docs/BUILDING.md#platforms)

## Creatures in motion

<p align="center">
<img src="docs/screenshots/horned-reaper-attack.webp" width="49%" alt="The Horned Reaper's attack: the original and the modern model">
<img src="docs/screenshots/mistress-dance.webp" width="49%" alt="The Mistress's dance: the original and the modern model">
<br><em>Original on the left, replacement on the right. The Horned Reaper attacks and the Mistress dances.</em>
</p>

Both versions play the same action. The original uses the meshes from your installation.
A mod can supply a skinned model with its own animations, without changing the creature’s rules.

![The game's own creatures and our models of them, the same place, light and pose](docs/screenshots/models.jpg)

A mod can also add a creature. The [Plague Doctor](mods/plague-doctor/README.md)
heals allies, poisons enemies and studies the dead. Follow the [model guide](mods/MODELS.md)
to see how the engine chooses an animation for each job.

![New creatures with models of their own: Dragon, Plague Doctor, Overseer](docs/screenshots/new-creatures.jpg)

*[Dragon](mods/dragon/), [Plague Doctor](mods/plague-doctor/) and [Overseer](mods/overseer/).*

On desktop, open **Options → Mods** before starting a new game. Pick a Modern
model to change a creature’s appearance without changing its rules, or try
Dragon with a 25-tile Treasury and 20,000 gold. The [catalog](mods/CATALOG.md)
lists all 28 mods. The browser build leaves out the nine model mods.

## Inside the dungeon

<p align="center">
<img src="docs/screenshots/digging.jpg" width="49%" alt="Imps digging gold">
<img src="docs/screenshots/bathhouse.jpg" width="49%" alt="The Bathhouse, a room added by a mod">
<br><em>Imps mining gold. Next door, the Bathhouse adds somewhere to rest and recover.</em>
</p>

<p align="center">
<img src="docs/screenshots/bathhouse-fountain.jpg" width="49%" alt="The Bathhouse's water and fountain up close">
<img src="docs/screenshots/club.jpg" width="49%" alt="The Strip Club, another room added by a mod">
<br><em>The fountain up close, and the bar in the Strip Club. Both rooms are mods.</em>
</p>

<p align="center">
<img src="docs/screenshots/bathhouse-pool.jpg" width="49%" alt="The Bathhouse from above: its pool and fountain, a Bile Demon, a Salamander, a Mistress and a Fairy">
<img src="docs/screenshots/strip-club-dance.webp" width="49%" alt="The Mistress dancing at the Strip Club's pole">
<br><em>The Bathhouse pool and the club stage in use.</em>
</p>

The [Bathhouse](mods/bathhouse/README.md) adds a need as well as a room.
Creatures take a break, find a place in the pool and leave healthier.
You can play with both rooms in [The Velvet Aqueduct](mods/velvet-aqueduct/README.md),
a three-keeper skirmish drawn in [ASCII](docs/MAPS.md).

## Light and stone

**Shadows.** The same pillar with wall shadows off, with the map’s solid blocks
casting shadows, and with ray tracing on supported Apple hardware.

![One pillar three times: no wall shadows, wall shadows, ray traced](docs/screenshots/shadows-detail.jpg)

**Relief.** The engine builds a normal map from the texture as it loads. Watch
the light catch the edges of the gems on the right.

![A wall of gems without relief and with it](docs/screenshots/relief-detail.jpg)

**Lighting mods.** One camera position, three looks: Default, Torchlight and Depths.

![One corner of a dungeon in three looks: Default, Torchlight, Depths](docs/screenshots/looks.jpg)

**Creature glow.** With [Glow](mods/glow/) enabled, the Firefly’s light moves
with its body and spills onto the stone around it.

![Without and with Creature glow: the Firefly lights the walls and floor around it violet](docs/screenshots/glow.jpg)

## Through a creature’s eyes

<p align="center">
<img src="docs/screenshots/dragon.jpg" width="49%" alt="Dragon, a new creature">
<img src="docs/screenshots/possession-mistress-bile-demons.jpg" width="49%" alt="Mistress and Bile Demons, seen from a possessed Dark Elf">
<br><em>The Dragon. On the right, a Mistress and Bile Demons seen from a possessed Dark Elf.</em>
</p>

![The torture chamber: a Fairy on the wheel, a Mistress beside it](docs/screenshots/torture-chamber.jpg)

<p align="center">
<img src="docs/screenshots/mistress-fairy.jpg" width="49%" alt="Mistress and Fairy">
<img src="docs/screenshots/dark-elf.jpg" width="49%" alt="Dark Elf">
<br><em>Mistress and Fairy. Dark Elf.</em>
</p>

<p align="center">
<img src="docs/screenshots/torture-chamber-fairy.jpg" width="49%" alt="A Fairy on the wheel">
<img src="docs/screenshots/torture-chamber-mistress.jpg" width="49%" alt="A Mistress on the wheel, seen from a possessed Fairy">
<br><em>The torture chamber from above and from the viewpoint of a possessed Fairy.</em>
</p>

## Make it yours

| Start with | Try this |
|---|---|
| [Imp triage](mods/imp-triage/README.md) | Make a dropped imp dig first, but an idle one rescue a wounded creature. |
| [Duel](tools/dk2map/examples/Duel.toml) | Draw two hearts and a contested portal in ASCII. [Check the route in the engine.](docs/MAPS.md) |
| [Bathhouse](mods/bathhouse/README.md) | Follow a new room from its tiles and furniture to the need that brings creatures in. |
| [Plague Doctor](mods/plague-doctor/README.md) | Give a creature a skinned model, named moves and a place in the dungeon. |

[Browse the mod catalog](mods/CATALOG.md) · [Modding reference](mods/README.md) · [Model pipeline](mods/MODELS.md)

## Inside the engine

One C++17 simulation runs at 20 Hz. The Apple host draws with Metal 4; the Linux,
Windows and browser host uses SDL3 and WebGPU. Network peers run the same simulation
in lockstep. You can build and test the model pipeline without game data or a GPU.

[Build from source](docs/BUILDING.md) · [Follow one tick](docs/ARCHITECTURE.md) · [Find a first contribution](CONTRIBUTING.md)

## Acknowledgements

Our thanks to:

- **Bullfrog Productions** for creating *Dungeon Keeper II*.
- **DiaLight and the [Flame](https://github.com/DiaLight/Flame) contributors** for reverse-engineering the original game. Flametal grew out of their work.
- **The [OpenKeeper](https://github.com/tonihele/OpenKeeper) contributors** for documenting the game's file formats and mechanics. Their notes helped us read room definitions and understand how creatures choose their work.

---

Made with love for Dungeon Keeper II, with AI assistance from Fable and Codex.
Flametal-authored code is licensed under [Apache 2.0](LICENSE). Eight creature models
have a [separate license](mods/MODEL-LICENSE.md) for use with Flametal. See [NOTICE](NOTICE) and
[third-party credits](licenses/README.md) for other work. Dungeon Keeper II belongs to
Electronic Arts. This project is independent and is not endorsed by EA.
