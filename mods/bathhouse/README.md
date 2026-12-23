# Bathhouse - a new room, and a template for making one

A Roman bath deep in the dungeon. Creatures of a keeper who has one go there
every six minutes, soak in the pool, mend and calm down; a keeper who could
build one and has none finds them souring. Everything it is lives in this
folder; copy it to start a room of your own.

| File | What it is |
|---|---|
| `mod.toml` | Its name, description and kind (`content`) in the Mods tab. |
| `game.toml` | The room (`[new_rooms.Bathhouse]`), its behaviour (`[rooms.*]` keys there), its floor's light (`[terrain.Bathhouse]`) and the need that fills it (`[needs.bath]`). |
| `Data/Meshes/BATHHOUSE<n>.kmf` | Its fifteen pieces, made by `source/make.zsh`. |
| `Data/Meshes/BATH_FOUNTAIN.kmf` | The steaming fountain that stands in a 5x5 bath where a Temple has its hand (`[new_objects."Bath Fountain"]`, `ritual_object`). |
| `textures/*.png` | Their textures, and its panel icon `gui_rooms_bathhouse.png`. |
| `source/pieces.py` | Draws the pieces (OBJ), in code: nothing taken from the game's own. |
| `source/make.zsh` | `pieces.py` -> `kmf_tool from-obj` -> `Data/Meshes`. |
| `source/prompts/` | The prompts the textures and the icon were made from, and how (`source/prompts/README.md`: the model, the game's pictures used as style references, `tools/image/` to finish them). |

The game reads `mod.toml`, `game.toml`, `Data/` and `textures/`; `source/`
and this file are for people.

## Making a room of your own from it

1. Copy the folder (`mods/<yours>`), rename the room in `game.toml`
   (`[new_rooms.<Name>]`, `title`, the `[terrain.<Name>]` and the need's
   `room`) and in `mod.toml`.
2. Pick its `base`: the original room whose layout and furniture it takes
   (the Bathhouse is laid out as the Temple: a ring of floor round a sunken
   middle). `works = true` would make it do the base's work too.
3. Its pieces: `art_from` is the base's piece prefix (`TEMPLE`), `art_to`
   yours; ship `Data/Meshes/<art_to><n>.kmf` for the pieces you make, the
   base's are drawn for the rest. `kmf_tool list <game> <prefix>` lists the
   base's, `kmf_tool to-obj` shows one in Blender (as a guide to size and
   placement: the base's own pieces stay out of a mod), `source/pieces.py`
   shows how each is drawn and where it sits.
4. Its look without new pieces: `tint` (its pieces and icon in a colour),
   its floor's `light` / `ambient` / `light_height_percent`.
5. Its centrepiece (a 5x5 room): `[new_objects.*]` with your mesh and
   `ritual_object` / `ritual_effect` in the room's keys.
6. What it does: a need that sends creatures there (`[needs.*]`: how often,
   how long, health, calm, which creatures), `wade_percent` and
   `ambience_seconds` for a pool. Water on a piece is best the game's own
   texture `Water0`: the engine draws it with its water shader.
7. Start a new level with the example from the checkout root (`GAME` is the original installation):

   ```sh
   python3 tools/native/run_level.py --game "$GAME" --level Level1 --mod bathhouse --all-rooms --gold 10000
   ```

   Select Bathhouse and build a 5×5 room to see its pool and central fountain. The bath need is due after 360 seconds, not on placement. To pre-place a test area, use the host's `--room NAME X Y W H` (not a wrapper flag). For your own mod, substitute its folder name for `bathhouse`.

See the [mod guide](../README.md) for load order, file formats and keys.
