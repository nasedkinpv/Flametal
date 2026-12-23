# Credits

## Model

This work is based on "Plague Doctor" (https://sketchfab.com/3d-models/plague-doctor-41f7a1dfd6984135b876f334908e3ca4)
by BeardenInc (https://sketchfab.com/BeardenInc), licensed under CC-BY-4.0
(http://creativecommons.org/licenses/by/4.0/).

`Data/Models/plague-doctor.glb`. Changes: the soil base
taken off, emission dropped (and, then, its normal and gloss pictures), its colours brightened (x1.4), an occlusion a
vertex baked from its own shape (2026-11-30), scaled to 0.70 of a tile and stood on the floor, its animation named
`idle`, the lower half of its robe skinned to the thighs as well as the hips; 21 moves added (below); exported as one
GLB.

## Clips

- Its own idle, with the model.
- The other moves are retargeted from the Universal Animation Library and the Universal Animation Library 2 (Standard)
  by Quaternius (https://quaternius.com/packs/universalanimationlibrary.html,
  https://opengameart.org/content/universal-animation-library-2).
- On top of them (source/moves.py): the crow's life, the walking stick, the head turned to the crow, sleeping, the
  staff dropped, hanging in the hand, and the cloth's, the bell's and the censer's secondary motion.

## Props

None: its staff, crow and censer are the model's own.

## Cards

Its portrait and icon (`textures/gui_creatures_evil_plague-doctor-bg.png`, `textures/gui_creatures_evil_plague-doctor.png`): made with
gpt-image-2.6-sunburst from our model's render (OpenAI's image model; the render of `Data/Models/plague-doctor.glb` by
tools/models/creature_cards_render.py the only picture given to it), cut and scaled by
tools/image/texture.py (the picture alone: the game draws the frame) (`source/cards.md`).

## Tools

Made with the project's own tools in Blender (tools/models/: prepare_model.py, retarget_ual.py, bake_ao.py,
model_maps.py; `python3 tools/models/build_mod.py
plague-doctor`). Nothing of them is shipped.

## Licences

- "Plague Doctor" by BeardenInc (the model, its idle): CC BY 4.0, credited above.
- Universal Animation Library and Universal Animation Library 2 (clips): CC0 1.0 (public domain).
