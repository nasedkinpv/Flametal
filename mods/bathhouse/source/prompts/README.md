# How the Bathhouse's pictures were made

Each picture: one generation (model `gpt-image-2.6-sunburst`, 1024x1024,
quality high), then `tools/image/texture.py` to make it repeat and size it. The references are the
game's own HD-pack pictures (`~/Library/Application Support/Dungeon Keeper II/resource-pack/textures`),
sent as a style reference only: the prompt asks for new art in that look.

| Picture (textures/) | Prompt | Reference | After |
|---|---|---|---|
| `Bath_Floor.png` | `Bath_Floor.txt` | `Slab Floor_DIRTY.png` | `texture.py resize --size 512` (one slab with its own joint: it repeats by its joint) |
| `Bath_Mosaic.png` | `Bath_Mosaic.txt` | `Slab Floor_DIRTY.png` | `texture.py seamless --band 0.12 --size 512` |
| `Bath_Wall.png` | `Bath_Wall.txt` | `Slab.png` (the Temple's wall) | `texture.py seamless --axes x --band 0.2 --size 512` (one wall height: it repeats across only) |
| `Bath_Column.png` | `Bath_Column.txt` | none (generations) | flutes drawn to their period from its marble; the column's geometry has its own flutes too |
| `gui_rooms_bathhouse.png` | `gui_rooms_bathhouse.txt` | `GUI_Rooms_temple.png` | `texture.py resize --size 128` (the model draws a frame in the game's style), then that frame cut off - 14 pixels a side, 100x100 left: the game draws every item's frame itself |

The pool's water has no picture of its own: it is the game's `Water0`, drawn by the engine's water
shader.

Finishing the wall from the repository root (`W` a scratch folder containing your own `wall.png`):

```sh
tools/image/texture.py seamless "$W/wall.png" mods/bathhouse/textures/Bath_Wall.png --axes x --band 0.2 --size 512
tools/image/texture.py montage mods/bathhouse/textures/Bath_Wall.png "$W/wall_3x3.png"   # look at the repeat
```

What made them right, learnt on the way: say it is deep in a dungeon, old and grimy (without it the
model draws clean modern tiles); ask for the reference's darkness and painterly, not photographic,
look; one slab or one wall height per picture; avoid perspective and objects.
