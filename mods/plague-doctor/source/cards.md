# The Plague Doctor's cards: how they were made

Its portrait (`textures/gui_creatures_evil_plague-doctor-bg.png`, 200x456) and icon (`textures/gui_creatures_evil_plague-doctor.png`,
200x200) are pictures made with OpenAI's gpt-image-2.6-sunburst from our own model's render, then cut and scaled here
to the shape of a card's window, 50:114 and 1:1 (2026-12-01; the owner authorised the model). They are the picture
alone: the game draws every card's steel frame itself (`src/native_game/HudStyle.h` `framedCard`), so they were cut
again that day from the same chosen pictures, without the band first drawn round them at 64x128 and 64x64. They are not built by
`build_mod.py`: the files in `textures/` are kept as made. What went in is our own render alone: no picture of the
game's went to the model. The game's cards were looked at and their style put into words (below) - nothing of them is
in these pictures.

## Render and crop

The inputs, scratch renders and generated alternatives are not bundled. These are
the render and crop settings used for the chosen cards; use your own artwork
for the intermediate portrait and icon. Finished cards are in `textures/`.

```sh
B=/Applications/Blender.app/Contents/MacOS/Blender
$B -b --factory-startup -P tools/models/creature_cards_render.py -- mods/plague-doctor/Data/Models/plague-doctor.glb .cache/cards/plague-doctor/render --head b_Face_013 --portrait 0.69,0.46,-15 --icon 0.82,0.34,90 --icon-hide b_Staff_017,b_Crow_Body_034,b_Accesoire_026,b_Arm_Upper_Right_023 --light 0.6
# the render put on a flat ground (portrait 19,28,71; icon 40,40,40) -> .cache/cards/plague-doctor/inputs/portrait.png, icon.png
python3 tools/image/texture.py card .cache/cards/plague-doctor/portrait/cand_03.png mods/plague-doctor/textures/gui_creatures_evil_plague-doctor-bg.png --kind portrait --zoom 1.05 --y 0.03
python3 tools/image/texture.py card .cache/cards/plague-doctor/icon/cand_02.png mods/plague-doctor/textures/gui_creatures_evil_plague-doctor.png --kind icon --zoom 1.02
```

Three of each were made (`n = 3`, quality high); chosen at the panel's size beside the Bile Demon's and the Warlock's
own cards: portrait `portrait/cand_03.png`, icon `icon/cand_02.png`. The same words give other pictures each time: a redo is a new choice.

## The game's style, in words

- The portrait: a head-and-shoulders bust, the head in the upper half, the chest at the foot, turned a little; a
  pre-rendered look simplified to flat shapes with two or three tones, strong dark outlines, a warm key light from
  the upper left and a cool rim; on one flat deep navy blue (19, 28, 71). The game's is 64x128, a 6-pixel riveted steel band
  and a black line round a 50x114 picture; ours is that picture alone.
- The icon: the creature as a sign - a flat silhouette emblem of pale silvery-white metal, gently bevelled, its
  features cut in dark grey, filling most of the square; on near-black with a murky olive glow from the lower left.
  The game's is 64x64, the same band round a 50x50 picture; ours is that picture alone.

## The prompts

Portrait:

> Restyle this 3D render into a creature portrait card for a late-1990s dark-fantasy dungeon strategy game. Composition: a head-and-shoulders bust, the head in the upper half of the picture, the shoulders and chest reaching the bottom edge, the figure centred in a tall narrow vertical band - keep everything important within the middle 60% of the width - turned slightly, looking a little toward the viewer. Style: a crisp pre-rendered CG look simplified almost to vector art: flat areas of colour with two or three tones of shading, strong dark outlines around the silhouette and the main shapes, a bright warm key light from the upper left with a cool rim light on the other side, deep shadows, rich saturated colours, little fine texture, readable at a tiny size. Background: one flat, even, deep navy blue (#131C47) - no gradient, no scenery, no glow, no text, no border, no frame. Keep the creature's own design, proportions, colours and features exactly as in the render:
 a plague doctor in a ragged olive-green hooded cloak, a long pale bone-coloured bird-beak mask with round glowing yellow-green glass eyes, a dark leather coat laced at the chest with a small cross on a cord, a little brass bell hanging on its chest.

Icon:

> Turn this 3D render into a creature icon for a late-1990s dark-fantasy dungeon strategy game's control panel: a single emblem of the creature's head, drawn as a flat silhouette glyph of pale silvery-white metal, gently bevelled (white on its upper edges, light grey in the middle, darker grey on its lower edges), its features - eyes, mouth, ridges - cut into it as dark grey shapes and lines, no other colour on the emblem. The emblem centred and filling about 75% of the square. Background: almost black, with a faint murky olive-green glow rising from the lower-left corner, fading to black towards the top and the right. Flat, vector-like, strong clean shapes, readable at 50 pixels across. No text, no border, no frame. The emblem keeps the creature's own silhouette from the render:
 a plague doctor's hooded head in profile facing left - the hood, the long curved bird-beak mask, one round goggle eye.
