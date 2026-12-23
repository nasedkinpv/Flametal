# Skinned models: a creature drawn by a model of its own

A mod can draw a creature with a skinned glTF model in place of the game's meshes: `model = "<name>"` in its
`[creatures.*]` or `[new_creatures.*]` table draws it from the mod's `Data/Models/<name>.glb`. The first part of this
page is the **contract**: what the engine reads from such a file and what it plays when. The second part is **how
one is made**, from a downloaded or commissioned model to a mod. Start with
[Plague Doctor](plague-doctor/README.md), a new creature based on the Warlock, drawn with
[BeardenInc's model and credited animations](plague-doctor/CREDITS.md). Its finished GLB is
enough to run the checks. Some techniques below describe optional models from other builds;
see [the catalog](CATALOG.md) for what is actually in this tree.

## Part 1. The contract

The code is the reference: `src/native_game/ModelClips.h` (the moves and their names), `src/native_game/GltfModel.h`
(what is read), `src/native_game/CreatureModels.cpp` (how it is drawn), `WorldStream::animationFor` (which move when).
`model_mods_check` holds every shipped mod to it (below, "The checks").

### The file

`Data/Models/<model>.glb`: glTF 2.0 binary, one file with its buffer and pictures inside.

- Triangle meshes, skinned (up to four joints a vertex) or not, with `POSITION`, `NORMAL` and `TEXCOORD_0`
  (`TANGENT` if it has them; else made from the UVs). Up to **65,535 vertices** in all and **256 joints** (a skin's,
  and each node that carries an unskinned mesh).
- Animations of node translation, rotation and scale (`LINEAR`, `STEP`; `CUBICSPLINE` by its keys). The engine
  samples a clip at any time between its keys; 24 keys a second is what the tools write.
- Its axes: **+y up, facing +z, one unit a tile** (glTF's own). Stand it on the floor at its origin (y = 0) and
  centred on it. The game's creatures stand 0.5-0.75 of a tile: the Warlock 0.62, the Mistress 0.71, the Bile Demon
  0.535 (`kmf_tool anim-to-obj "$GAME" Warlock-Idle1 DIR` writes a creature's frames to measure). The shipped models:
  0.52 (bile demon) to 0.76 (dragon, its spread wings).
- Not read: morph targets, sparse accessors, a second UV set, vertex colours, cameras, lights, extensions, emission.

### Surfaces and maps

Each material: its base colour picture (PNG) and `baseColorFactor`, `alphaMode` (`MASK` cuts out, `BLEND` is
translucent), `doubleSided` (a sheet - a wing, a cape - lit on the side the eye is on). Besides its colours a model may
bring, all PNG on its first UVs, with glTF's own meaning:

- `normalTexture` (tangent space, green towards the picture's top - glTF's and Blender's; its `scale` read);
- `metallicRoughnessTexture` (green roughness, blue metal; `roughnessFactor`, `metallicFactor` multiply it);
- `occlusionTexture` (red: white open, dark in its creases; `strength` read) - one picture for the last two is fine,
  as glTF packs them;
- or, for a model whose UVs overlap or mirror (one half painted over the other, as a downloaded model's often are),
  its occlusion a vertex at a time: the attribute `_OCCLUSION` (SCALAR, 0..1, white open; glTF's way for an
  application's own, a viewer ignores it).

The game lights every surface of a model per pixel (Options: Detailed model lighting): by its normal map's normal,
its creases darker by the occlusion, a faint sheen where it is smooth and its own colour's highlight where it is
metal; a model without maps is lit per pixel by its own normals. The Light setting (Auto's choice on older Apple
GPUs, such as the M1 iPad) leaves out the normal map, the highlights and metal: the occlusion and the shape still
tell. Keep the maps 1024 a side (each costs 4 MB of video memory) and the base colour 2048.

How the light falls on it (NATIVE PRESENTATION): the dungeon's even light (the terrain's fill lights and the ambient,
most of what lights a creature) comes from above - a face turned up takes a third more, one turned down 0.6 of it,
and near the floor less (where no shadows are traced that is what sets a model on the ground); torches, the hand and
spells' lights each from their own place. The glow a creature carries (`light_color`) lights the floor and others
round it, and the model's own outline near it a little (a rim), not the model itself. So light it as it is meant to
look: colours as the designer made them rather than lifted for the dark (`--gamma` above 1.15 flattens it), its shape
in the normal map and the occlusion.

### Moves: which clip plays what

A creature's moves are the model's animations, taken **by name, any case**. Each move takes the first of its names
the model has, then a clip named exactly `idle`, then the model's first clip (`model_mods_check` fails a model that
falls that far). After the move's own name come what other people's models call it, then the near move one without
it takes:

| Move | Names tried, in order | When the game plays it (`WorldStream::animationFor`) |
|---|---|---|
| `idle` | idle | nothing to do; its **first frame** is how it stands between idles (make it a good pose) |
| `idle2` | idle2 | now and then, with nothing to do |
| `walk` | walk, walking, move | going anywhere, fleeing too |
| `run` | run, running, walk, walking | going to report danger |
| `drunk` | drunk, walk | walking drunk |
| `melee` | melee, attack, punch | fighting, training, digging, tolling a crypt's bell |
| `cast` | cast, spell, melee, attack, punch | **once**, from choosing a spell to its going off (its slot's cast delay and a turn: the Warlock's 3 s), held at its end |
| `die` | die, death | **once**, falling dead or knocked out; its **last frame** is the body, and how one carried off lies |
| `stunned` | stunned, idle | frozen, dazed (set down off its rooms, struck by lightning) |
| `happy` | happy | celebrating, cheering at its spot |
| `dance` | dance, happy | at a crypt, at a casino's jackpot |
| `in_hand` | in_hand, held | in the keeper's hand (below) |
| `sleep` | sleep | in its lair, on its bed (the Warlock's is a chair, the Mistress's an upright cabinet she sleeps standing in) |
| `eat` | eat | eating |
| `drink` | drink, eat | at a casino's barrels |
| `research` | research | in the library, at a casino's tables |
| `manufacture` | manufacture, melee, punch | in the workshop |
| `pray` | pray | in the temple (and the Bathhouse's prayer) |
| `whip` | whip, melee, punch | torturing a prisoner |
| `tortured` | tortured | on a torture wheel: laid flat on a floor wheel 0.125 up, turning with it, or upright on a wall wheel half a tile up, rolling - make it spread out round its origin, its back just behind it, as the game's own are |
| `chair` | chair, tortured | a prisoner in the electric chair, sitting at its origin |
| `angry` | angry | not played yet |
| `dragged` | dragged, die, death | not played yet |
| `fall_back` | fall_back, die, death | not played yet |
| `get_up` | get_up | not played yet |

The original numbers its moves by slot, and some creatures reuse a slot for a move of their own; a model for one of
them names that clip as the slot's move:

- an Imp's `melee` is its digging, its `eat` claiming a tile, its `sleep` reinforcing a wall;
- the Horned Reaper's `chair` (slot 25) is his stamp on a chicken, `dragged` (slot 3) his entrance at a Portal Gem
  win, `pray` (slot 23) his taking the gem, `idle` (slot 20) his roar (mods/modern-horned-reaper).

**Variants.** A clip named with a dot is a variant of the name before it: `dance.boom`, `dance.bass` and `dance` (if
there) are all `dance`; `melee.claw` answers `melee` too. A move with several plays one of them for **10 seconds**
(`CreatureModels::kVariantSeconds`) from its start, then another - which one, from the creature and that stretch of
time, so two dancers side by side differ. Only the look: nothing of the game reads it (saves, network games and the
hashes are the same with or without).

**Walks go by the way gone.** A `walk`, `run` or `drunk` is played by the distance covered, not the clock:
`seconds x v / dist` of it, v the creature's speed and dist its base's ArtResource dist (Creatures.kwd, the walk
ArtResource's 16 bits at +76; 4096 a tile: the Warlock's walk 778 and run 1839, the Mistress's 573, 1228 and drunk
3424, the Bile Demon's walk 2158, the Horned Reaper's 4833). A clip whose planted foot goes back at dist / 4096 tiles
a second at its own speed keeps its feet on the floor at any speed. A base with no run dist (the Bile Demon's) plays
its walk instead of a run clip that would slide.

**In the hand.** A model with an `in_hand` (or `held`) clip is drawn with its origin at the hand's pinch, as the
game's own are: make it hang below its origin (by the scruff). One without hangs by its head as it stands.

**Moves blend.** A creature changing move is carried from the pose it was in to the new move over 0.2 s
(`CreatureModels::kMoveBlend`) rather than cut. Between the game's turns (20 a second) it is drawn where it is on its
way - its place and heading by the fraction of the turn gone - and its clip at the time reached, between its keys.

### A need's clip and the centrepiece

A room's need (`[needs.<key>]`, mods/README.md "Making a new room") may name `clip = "<key>"`: a creature drawn by a
skinned model plays its animation of that name when it has one (with variants, as moves have), before a mesh of
`[creature_animations.*]`; one without plays the need's `animation`. With `centre = 1` the creature goes to the centre
of the room's 5x5 first and is drawn there from the tile's centre, facing the map's +y, so a move made about the
centrepiece lines up with it (mods/modern-mistress's `pole_dance` at the Strip Club's pole: made about the pole, her hands on it and her feet on
its stage by IK, mods/modern-mistress/source/moves.py). Give such a move one clip, no variants: a variant's turn would
cut her from one side of the centrepiece to the other.

### Props and chains

The engine has no props of its own: what a creature holds or wears is part of its model - a mesh skinned to bones of
its own in the same skeleton (a scythe on a bone under the hand, a whip's handle and lash, a ponytail's chain), so it
rides every move and a move may turn it, swing it or drop it. Its pictures are the model's: a prop may bring a
material of its own with its own maps (mods/modern-horned-reaper's scythe) or take a patch of one the model has
(mods/modern-mistress's whip). It counts in the 65,535 vertices and 256 joints.

### The keys

In `[creatures."<name>"]` (the game's own creature: a re-skin) or `[new_creatures."<name>"]` (a new creature,
mods/README.md "New creatures"):

| Key | What it does for a model |
|---|---|
| `model = "<name>"` | draws it by `Data/Models/<name>.glb` in the mod instead of its art. A unique creature (the Unique Mistress) has its own record and keeps the game's art |
| `portrait`, `icon` | a new creature's cards, by texture name, read from the mod's `textures/` (`\` written `_`); the shipped rule: `gui\\creatures\\evil\\<mod>-bg` and `gui\\creatures\\evil\\<mod>`. The picture alone, 50:114 and 1:1: the game draws the frame (step 7). **A re-skin keeps the game's own cards**: it is the same creature, and the player knows it by them (the keys work in `[creatures.*]` too, but no shipped re-skin uses them) |
| `scale_percent` | its size, times this (100: as the model is) |
| `tint = 0xRRGGBB` | its colour multiplied |
| `light_color`, `light_radius`, `light_height`, `light_flags`, `light_strength_percent` | the glow it carries (above) |
| `sound` | (`[new_creatures.*]` only) its voice, another creature's sound category |

`model` is read from `game.toml`, so a save and a network host carry it as they carry a content mod, whatever the
mod's kind. Everything else the creature does - its numbers, jobs, spells, speed, its walk's dist - is its record's
(the base's for a new creature, with its own keys).

### How it is drawn, and what it costs

The model goes to the GPU once in its bind pose with each vertex's joints and weights; a creature a frame is its
bone matrices, worked out from its clip and blended from move to move, and the GPU skins it (place, normal and
tangent), then lights and shadows it as the game's own creatures. A long animation costs no more memory than a short
one. A host that poses but does not skin gets each clip baked at 20 frames a second instead (10,000 vertices: 2.4 MB a
second of clip, its normals the first frame's). Tens of creatures are drawn at once: keep a model to a few thousand
vertices where it can be (the shipped ones: 3,400-15,800).

Looking at one in the game: `DK2_MODEL_CLIP=<name>` (in the environment, or `native_play --env DK2_MODEL_CLIP=die`)
draws every skinned model in that clip whatever its creature does; `DK2_TRACE_RENDER=<creature id>` (or `all`) prints
what is drawn of it, a frame a line.

## Part 2. Making one

You need Blender (4.2 or later; the shipped ones were made with 5.2), Python 3 with Pillow, the built game
(`tools/native/build.zsh`) and the original game, `GAME` below. Every tool is in `tools/models/`; each file's head
lists all its options, and is the reference where this page is short.

### One command

For your **own** mod, provide the exact inputs to the build recipe. Only run recipes and
Blender scripts you trust. Source archives and intermediate bakes are not bundled: the
Plague Doctor recipe, for example, needs a specific AO bake. A fresh bake may have a
different digest; pin your own inputs when making a new recipe.

```sh
python3 tools/models/build_mod.py <mod> [--stages moves,maps] [--only walk,idle] [--out DIR] [--sources DIR] [--blender PATH]
```

`mods/<mod>/source/inputs.toml` lists the original files it is made from - each with its name as `CREDITS.md` gives
it, where it came from, its licence, its sha256 (checked before a build). Supply these under
`--sources DIR`, `$MODEL_SOURCES` or `.cache/model-sources`; a zip with a `member` is unpacked.
`mods/<mod>/source/build.toml` lists its stages, in this order, each optional: **prepare** (the model made ready),
**rig** (its skinning put right), **props** (what it holds or lacks), **moves**, **maps**, **cards** (none of the
shipped mods has one now: their cards are made once, step 7), **check** - each a
tool of `tools/models/` and its arguments, with `{<input key>}` for an input's file, `{work}` the work folder
(`.cache/build/<mod>/`, kept between runs: `--stages` reruns a few), `{model}` the model it makes, `{textures}` the
cards' folder and `{mod}` the mod's. `--out DIR` writes the model and cards there instead, to compare with what is
shipped. The head of `build_mod.py` says the rest. A new mod copies the nearest example's two files and changes them;
the steps below say what each stage does and how to choose its arguments.

### 1. A model and its licence

- **A licence that lets you ship it**: CC0, CC BY, or a model you or the project made (the owner's Meshy AI models). Not
  "personal use", not a game's ripped model, and no clip you may not give away (a Mixamo clip, which most
  auto-rigged downloads come with). Keep its licence file; credit it in `CREDITS.md` (below).
- **A skeleton the moves can drive**: a humanoid one (hips, spine, neck, head, two arms, two legs) takes clips made for
  others; anything else is keyed by hand (step 4c).
- **Small**: within the file's limits above; a 4096 picture is 16 MB where a creature on screen is a few hundred
  pixels.

### 2. Look at what it holds

```sh
$B -b --factory-startup -P tools/models/model_info.py -- model.glb
```

lists its meshes (what to take off: a patch of soil, a display stand), its bones with where each stands and how many
vertices it moves (what is skinned to what), and its animations. In Blender a glTF character faces -y, so **its left
is +x**: bones named `Right` may stand on its left - the names lie, the places do not. An automatic rig names its bones
`Bone_000` ...: render the mesh coloured by each bone's weight (Weight Paint, or a few lines painting each vertex by its
largest weight) from the front, side and above to see which is which (mods/modern-bile-demon, mods/dragon).

### 3. Make it ready: `prepare_model.py` (stage prepare)

Its stray parts taken off (`--remove`), its emission dropped, stood on the floor, centred, scaled to `--height` tiles.
Its own animations either named (`--action idle`: the one it came with is its idle) or dropped (`--drop-actions 1`:
exported in its bind pose; its clips are then read back from the downloaded file as a library of its own, step 4a).
Its pictures no larger than `--max-texture` (2048) and its surface maps kept at `--max-maps` (1024; `--base-only 1`
drops them). `--brighten` and `--gamma` lift the base colour alone - rarely needed now that the game lights a model
per pixel (1.15 at most). `--robe` gives a long robe skinned to the hips alone to the thighs too, so the legs carry
it (mods/plague-doctor).

### 4. Its moves (stage moves)

Each move is a glTF animation named as the game's move (the table above). Three ways to make them:

**4a. A humanoid with clips of its own** (mods/modern-mistress, overseer, modern-horned-reaper). A model made with
Meshy AI comes with clips from Meshy's library, authored for its skeleton. `retarget_ual.py` reads the downloaded file
as a library of the model's own skeleton, every bone onto itself (`MAPS["own"] = [(b, b) for b in bones]`, `--library
own=<file>`): its clips come through exactly, with the same trimming, timing, overlays and springs as a library's.
Judge every clip by eye, side by side at the game's camera, and use them **as authored**: a walk the model came with
is usually the best one. A layer forced onto a walk's posture (a longer stride, a hip sway) bent the Mistress's neck
and made her limp - `check_moves.py --gait` measures it (step 8).

**4b. A humanoid from animation libraries and motion capture** (mods/plague-doctor; the moves the others' own clips
lack). [Universal Animation Library](https://quaternius.com/packs/universalanimationlibrary.html) and
[Universal Animation Library 2](https://opengameart.org/content/universal-animation-library-2) by Quaternius (CC0, the
free Standard tier: `Animation Library[Standard]/Godot/AnimationLibrary_Godot_Standard.glb`, `Universal Animation
Library 2 [Standard]/Unreal-Godot/UAL2_Standard.glb`) have walks, a jog, sword swings, spells, deaths, sitting,
kneeling, eating, a knockback, getting up. [100STYLE](https://www.ianxmason.com/100style) by Ian Mason (CC BY 4.0) is
motion capture of a hundred walking styles, read as BVH (`--library sty=a.bvh,b.bvh` or a folder): a take is long and
walks about its room, so a move takes a stretch of it in seconds, `("sty/Drunk_FW", 32.96, 35.54, "s")`, and
`"in_place": True` takes its travel out. The mod's `source/moves.py` says how they become its moves (the head of
`retarget_ual.py` lists every key):

- `MAPS`: for each library, each model bone that follows a library bone, parents first, **matched by side** (by
  where the bone stands, not its name). A bone's rest is turned onto the library's by its direction and the
  character's front, so a forearm's twist carries over and two rigs that stand differently still move alike.
- `HOLD` (the clip whose first frame is how it stands), `STANCE` (bones that move from that stance: a hunched back
  walks hunched), `HELD` (hands that hold something stay so unless a move names them in `arms`).
- `FEET` and a move's `pace` (its base's dist / 4096): **no sliding feet** - the clip is stretched until its planted
  foot goes back at the pace the game plays it at; `flight` keeps part of a jog's time in the air. `GROUND` keeps
  knees out of the floor (the body raised); a move's `"ground": "body"` keeps all of it above (lying down).
- `MOVES`: one row a move - its clips (`"ual2/Consume"`, parts of them `(clip, from, to)`, played one after another),
  `once` (die, cast), `seconds` or `stretch`, `limit` (degrees a frame for a hand a library flips round), `overlay`
  (a few lines of Python turning bones on top, frame by frame). A loop's last 0.3 s ease into its first frame (`seam`;
  `seam_bones`: for those bones alone). `springs`: springs for this move alone (hair that comes simulated in the
  model's own clips, swung in a move made without them).
- `ALWAYS` (overlays on every move: a pet's life, a staff kept out of the floor), `CLEAR` (an upper arm turned out
  until its forearm and hand are clear of the body's faces, 20 degrees at most), `LAST` (after `CLEAR`: a prop
  turned out of the floor once it is out of the body), `KEEP_REST` (a heeled foot under a flat-footed actor).

Each move is posed frame by frame with nothing else playing: a model's own animation left playing bleeds into the
moves (the plague doctor's praying head once spun round in the Bathhouse).

**4c. Anything else, keyed by hand** (mods/modern-bile-demon: no legs; mods/dragon: four legs and wings). First its
skinning put right by `rig_edit.py` with the mod's `source/rig.py` (stage rig): a part found by flooding the mesh from a
point (a horn and the weight hanging from it), bones added (a jaw, a belly, a chain of links), soft regions of weight
(a belly that sags, eased out to nothing), the mesh itself reshaped (`r.reshape`: a fat belly). Positions are written
in the downloaded model's own numbers (`SOURCE_HEIGHT`) and scaled by `r.k`. Then `keyframe_rig.py` with its
`source/moves.py`: `POSES` as turns about the creature's own axes (whatever way the rig rolled its bones), `MOVES` as
eased keys and overlays a frame, `SPRINGS` for what lags and settles (`hang`, `stretch`, `turn`, `length`), `GROUND`
and `LIMIT`. `rig_motion.py` adds the procedural parts for any rig: `gait()` (legs walking with their feet planted at
the base's pace, the body bobbing and rolling), `plant()` (two-bone IK with a knee pole, so a leg does not flip its
bend), `chain_wave()` and `chain_bend()` (a tail, a neck), `breathe()`, `look_at()`. Match the original's rhythm from
facts only: Creatures.kwd's lengths and paces (`kmf_tool anim-to-obj` shows its frames; nothing of them is copied).

### 5. Props and chains (stage props)

- **Something it lacks** - a whip, a rope, a tail - `add_chain.py`: a tapered tube along points you give (the prepared
  model's axes, from `model_info.py`), with a chain of bones parented to one of the model's, coloured from a patch of
  one of its own pictures (`--material`, `--uv`). Its bones then swing as `SPRINGS`; an overlay may pose them (a
  whip's crack: `rig.hang`, `rig.stiff`). Make what should hang hang in the bind pose.
- **Something it has but cannot move** - a ponytail an automatic rig left on the head, a shoulder and the spine, so it
  tears when the head turns - `add_chain.py --reskin 1`: the model's own loose parts lying along the line given to the
  chain's bones by how far along they lie.
- **A designer's prop in its hand** - `add_prop.py`: a static model merged in with its own material and maps, on a
  bone of its own under the hand, placed by the fist its clips close (`--at`, `--to-axis`: read off the model's own
  clips). A move may turn it in the fist or let it fall.

### 6. Maps and occlusion (stage maps)

`prepare_model.py` keeps the designer's normal and roughness-metal maps. The occlusion is baked from the model's own
shape in its bind pose, `bake_ao.py MODEL.glb ao.png --size 1024`, and put into the finished model with
`model_maps.py MODEL.glb OUT.glb --ao ao.png` (or `--source DESIGNER.glb` to take the designer's maps again; `--base
source --gamma G` its colours too) - its mesh, skin and moves left byte for byte. Look at its UVs first: `model_maps.py
MODEL.glb x --check-uv` says how much of them overlap or are mirrored. Where they do (the plague doctor's 67 %), a
picture would put one fold's creases on the other: bake it a vertex at a time instead (`bake_ao.py --vertex 1`,
`model_maps.py --vertex-ao`). `model_maps.py` writes one material's maps onto every material, so it is not for a
model whose prop has a material of its own (mods/modern-horned-reaper's occlusion is not baked yet).

### 7. Its cards (a new creature)

A re-skin keeps the game's own cards. A new creature needs two pictures, as the game's are: the panel's tall card, a
head-and-shoulders bust (the head in the upper half, the chest at the foot, turned a little) on one flat deep navy
blue; and the square icon, the creature as a sign - a flat emblem of pale silvery-white metal, its features cut in
dark grey, on near-black with a murky olive glow from the lower left. **A card is the picture alone, no frame**: the
game draws every card's riveted steel frame itself, at the size the card is shown (`src/native_game/HudStyle.h`
`framedCard`; the frame painted into the game's own cards, and an HD pack's, is cut away). So the picture has the
shape of the frame's window - the portrait 50:114, the icon 1:1 (the insides of the game's 64x128 and 64x64 cards) -
at any size from 50 across; the shipped ones are 200x456 and 200x200. Here is the recipe for the [Plague Doctor cards](plague-doctor/source/cards.md):

1. **A render of the model**, as the card wants it: `creature_cards_render.py MODEL.glb DIR --head HEAD_BONE --portrait
   CENTRE,SIZE,YAW --icon CENTRE,SIZE,YAW` (parts of its height, degrees from its front; `--head` the bone to centre on,
   `--icon-hide` what the sign leaves out, `--action` and `--frame` another pose, `--only portrait|icon`), put on a
   flat ground.
2. **Artwork from the render.** Draw your own portrait and icon or use art cleared for
   distribution. Compare several candidates at panel size. Do not use extracted game art.
3. **Cut and scaled** to the window's shape: `tools/image/texture.py card PICTURE.png
   textures/gui_creatures_evil_<mod>-bg.png --kind portrait [--zoom Z --y Y]` and `--kind icon` for the icon (the
   emblem whitened and set on a drawn ground); `--size` its width, 200.

Cards are finished assets, not rebuilt by the model recipe. Keep provenance and
author credits in `CREDITS.md`. The texture helper uses Pillow and NumPy.
`game.toml` names them `portrait = "gui\\creatures\\evil\\<mod>-bg"`,
`icon = "gui\\creatures\\evil\\<mod>"`. (`creature_cards_compose.py` frames a render as it is, at 256x512, for a
first look.)

### 8. The checks (stage check)

By numbers, every bone of every move, frame to frame:

```sh
$B -b --factory-startup -P tools/models/check_moves.py -- MODEL.glb --once die,cast \
   --pace walk=573,run=1228 --feet LEFT_FOOT,RIGHT_FOOT --gait walk,run --posture HIPS,NECK,HEAD
```

- `FLIP`: a bone turning more than 45 degrees in a frame (a joint spinning round); `SEAM`: a loop whose last frame is
  not its first; the lowest point of each move (under the floor?). `--once` names the moves played once (no seam).
- `--pace` with `--feet`: `SLIDE`, a walk's planted foot off the pace the game plays it at, or drifting sideways.
- `--gait` with `--posture`: `HUNCH` (the spine leaning) and `NECK` (the neck or head bent) more than 12 degrees
  beyond the model's rest; `LIMP`, left and right steps more than 10 % apart in time or length.
- `--touch "ARM,BONES|BODY,BONES"`: `INSIDE`, how deep one part goes into another (crossed arms through a chest).
- `--round whip_,ponytail_`: round things, whose twist cannot be seen.

By eye: `move_sheet_render.py MODEL.glb DIR` and `move_sheet_compose.py DIR moves.png` lay every move out, from above
as the game's camera sees it and from the side, over a floor (`--views game,side,front,back`, `--floor off` for
`in_hand`). Then in the game, a floor laid in the open and the creature beside the game's own to see its size:

```sh
P=(--game "$GAME" --mods-root mods --mod <mod> --level Small --no-fog --terrain "Claimed Path" 13 13 14 14
   --spawn "<creature>" 3 17 17 --spawn Warlock 3 18 16 --look 17 17 --camera-height 2.8)
build/native-host-release/native_play "${P[@]}" --env DK2_MODEL_CLIP=walk --speed 0.02
```

`--speed 0.02` keeps them where they were put; `--spawn Dwarf 1 20 20` brings a fight; `--room Lair 14 14 4 4` and a
short day (`time_awake` in a `--game-config` file) put it to sleep (`--terrain` is laid after `--room` and replaces what
it covers); `--capture FILE --capture-after N` takes a picture after N frames (`--capture-frames 8 --capture-step 4` a
series; `DK2_FIXED_FRAME_MS=16.667` in the environment, the same game time a frame from run to run). A small skirmish map with only
the rooms you want (`tools/dk2map`) is quicker than a campaign level.

And the standing check over every shipped mod, under a second:

```sh
build/native-game-release/model_mods_check mods
```

It reads each model as the game does and fails a mod whose `mod.toml` has no kind or description, whose `CREDITS.md`
does not name every input of its `source/inputs.toml` (each with a licence), whose model is past the limits or names a
picture it lacks, a move of which falls to the model's first clip, a clip of which no move or need plays, a re-skin
that brings cards of its own, or a new creature whose cards are missing, named otherwise, not the window's shape (50:114, 1:1) or with a frame painted in; it prints each model's size, maps and which clip plays each move (`=name` a
fallback, `=idle*` the last one).

### 9. Ship it

- **Its name**: a re-skin of the game's own creature is `modern-<creature>` (`kind = "graphics"`: a look only, its
  record untouched); a new creature is named by itself (`kind = "content"`). The folder, the model
  (`Data/Models/<mod>.glb`, `model = "<mod>"`) and a new creature's cards all take the mod's name; a re-skin keeps
  the game's cards.
- **`mod.toml`**: `title`, `description` (one or two sentences for the Mods tab), `kind`.
- **`CREDITS.md`**, in the shipped mods' form: `## Model` (its name, by whom, its licence, what was changed),
  `## Clips` (whose, which, their licence), `## Props` (what was added and from what), `## Cards` (a new creature's:
  how they were made), `## Tools` (the project's own, nothing of theirs shipped) and `## Licences` (one line each). Record the specific distribution terms for every asset. Every input of `source/inputs.toml` is named there.
- **Its README**: what it is in the game, its choices, which clip makes which move, what is still not right; the
  rest is this page.

Turn it on in Options -> Mods; a mod with `game.toml` plays from the next new game, and a network game takes it from
the host.
