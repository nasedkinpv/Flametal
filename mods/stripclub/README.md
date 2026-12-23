# Strip Club - a new room

A velvet night club deep in the dungeon: red light, a worn plank dance floor, a bar counter with
stools along the wall, cocktail tables with velvet armchairs along the walls (one every second tile: a
bigger room has more), booths in the walls, and in a room with a 5x5 inside, a brass dancer's pole on a round stage at its centre.
Mistresses and Maidens of the Nest of a keeper who has one come every four minutes, dance most of a minute
and leave calmer - a Mistress now and then tipsy, walking drunk for a while (`drunk_percent`); a keeper
who could build one and has none finds them souring.

Made as the Bathhouse is (mods/bathhouse/README.md is the walkthrough; mods/README.md "Making a new
room" the parts); laid out as the Lair, nothing of the Lair's own (no beds).

| File | What it is |
|---|---|
| `game.toml` | The room (`[new_rooms."Strip Club"]`, its pole `ritual_object`, the bar `around_centre`, the tables `along_walls`), the two objects (`[new_objects.*]`), its light (`[terrain."Strip Club"]`), the need (`[needs.club]`). |
| `Data/Meshes/CLUB<n>.kmf`, `CLUB_POLE.kmf`, `CLUB_BAR.kmf` | Its pieces, made by `source/make.zsh` from `source/pieces.py` (shared drawing: tools/kmf/meshlib.py). |
| `textures/` | Plank floor, velvet wall, buttoned velvet, wood and brass (an image model, gpt-image-2.6, with the game's HD-pack pictures as style references: bridge planks, Slab, Library carpet), the bottles' glass (drawn), the icon (the picture alone, 100x100: the game draws every item's frame itself). |
| `source/prompts/` | The prompts. |

The optional `MIS_PoleDance.kmf` uses the original Mistress mesh and is excluded
from distribution. Without it, the room uses an animation from your game installation.
