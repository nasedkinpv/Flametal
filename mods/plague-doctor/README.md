# The Plague Doctor: a creature from a downloaded model

A creature of its own - its look, its moves, its numbers, its spells, its cards and its voice - made from a character
found on the web and two free animation libraries. How any such mod is made, and what the engine reads from its
model, is [the skinned models guide](../MODELS.md); this page has what is this one's own.

What it is in the game: a support caster of the middle rank. It throws a **Plague Vial** (poison: 32 a second for
25 s) from level 1, heals a wounded ally in a fight with a **Remedy** (1500) from level 3 and throws **Miasma** (a gas
cloud two tiles wide) from level 6; its keeper's creatures within two tiles of it mend 8 health a second (an aura). It
studies in the Library, brews in the Workshop, trains a little and will not torture; it sleeps in the Warlock's chair.
It comes to a keeper who has a Graveyard and a Library of nine tiles - where the dead are, the plague doctor follows.
The game plays it from the Warlock's record: everything not changed in `game.toml` is the Warlock's.

| File | What it is |
|---|---|
| `mod.toml` | its name and line in the Mods tab |
| `game.toml` | the creature, its spells and numbers, each line commented |
| `Data/Models/plague-doctor.glb` | the model and its 22 moves (built) |
| `textures/gui_creatures_evil_plague-doctor-bg.png`, `...doctor.png` | its portrait and icon, made with gpt-image-2.6-sunburst from its render (`source/cards.md`) |
| `source/inputs.toml`, `source/build.toml` | the files it is built from and the steps: [build recipe](../MODELS.md#one-command) (requires source archives and a matching AO bake) |
| `source/moves.py` | which library clip makes which move, and what is added on top |
| `CREDITS.md` | whose work it is |

## Its choices

- **The model**: ["Plague Doctor" by BeardenInc](https://sketchfab.com/3d-models/plague-doctor-41f7a1dfd6984135b876f334908e3ca4)
  on Sketchfab (CC BY 4.0), 4,445 vertices on 46 bones, one 2048 picture and an idle of its own. What `model_info.py`
  showed: `Object_8` is a patch of soil under its feet (`--remove`); its bones named `Right` stand on its *left*; its
  long robe is skinned to the hips alone (`b_Pelvis_03` moves 983 vertices, the thighs 34 each), so its legs would step
  through it - `--robe b_Pelvis_03,b_Leg_rIGHT_Upper_07,b_Leg_Left_Upper_04,0.44,0.14,0.75` gives the robe between 44 %
  and 14 % of its height up to 75 % to the thigh on its side. `--action idle` keeps its own animation as its idle;
  `--height 0.70` is to the top of the crow on its raised hand (its hood level with the Warlock's head);
  `--brighten 1.4` because it read as a dark smudge under the torches beside the game's creatures.
- **Its moves** (`source/moves.py`, the libraries' clips through `retarget_ual.py`): 19 bones mapped by side; `HOLD =
  "idle"` (the staff planted, the crow and the censer held up between moves); `STANCE` keeps its hunch in every move;
  its hands are full - `HELD` groups `staff` (its right arm) and `crow` (its left), moving only in the moves that name
  them. Walk and run timed to the Warlock's dists, 778 and 1839.
- **What lags and settles** (`SPRINGS`): the cape, the robe's panels, the bell on its chest, the crow on its hand, and
  the censer on its chains, which hangs straight down whatever the hand does.
- **On every move** (`ALWAYS`): the crow lives - its head snaps from look to look and holds, as a bird's does, and now
  and then it ruffles its feathers: calm while its master stands, alert in a fight, crying out as he raises the staff
  to cast, flustered when he is struck, in the hand or dying, its head tucked while he sleeps. The staff never goes
  through the floor: held upright (kneeling to pray) it slides up through his hand, held aslant it leans out.
- **Overlays**: the walking stick (its foot planted for half of each stride, going back with the floor), the head
  turned to the crow, pecking at its food, slumped asleep in its chair, the staff dropped as it dies, hanging by the
  scruff in the hand.
- **Its creases**: its UVs are mostly shared (`model_maps.py --check-uv`: 66.6 % of the picture overlapping, 42.8 % of
  the triangles mirrored), so its occlusion is baked a vertex at a time (`bake_ao.py --vertex 1`, `model_maps.py
  --vertex-ao`). The downloaded scene had a normal map, but this model was made before the game read one and the
  download is not kept: it has its occlusion alone.
- **Its cards**: made with gpt-image-2.6-sunburst from its own render - the bust in its hood and beak, the icon its
  hooded head and beak in profile as a pale metal sign - in the game's card style, the picture alone (the game draws the
  frame; `source/cards.md`).

## Which clip makes which move

| Move | Clip (UAL; `ual2/` the second library) | |
|---|---|---|
| `idle` | its own | the staff planted, the crow held up |
| `idle2` | ual2/Idle_Lantern_Loop | the censer lifted, its head turned to the crow |
| `walk` | Walk_Formal_Loop | with the walking stick |
| `run` | Jog_Fwd_Loop | |
| `drunk` | Walk_Loop | |
| `melee` | Sword_Attack | a blow of the staff |
| `cast` | Spell_Simple_Enter, _Idle_Loop, _Shoot | 3 s, once |
| `die` | Death01 | the staff dropped |
| `stunned` | Idle_Loop | |
| `happy` | Jump_Start, Jump_Land | a hop, its staff raised |
| `dance` | Dance_Loop | |
| `angry` | ual2/Idle_No_Loop | |
| `sleep` | Sitting_Idle_Loop | slumped in its chair |
| `eat`, `drink` | ual2/Consume | pecking at its food |
| `research` | Idle_Talking_Loop | |
| `manufacture` | Fixing_Kneeling, its kneeling middle | |
| `pray` | Fixing_Kneeling, one pose held | 4 s |
| `tortured` | Push_Loop | |
| `in_hand` | none: an overlay | hanging by the scruff |
| `fall_back`, `get_up` | ual2/Hit_Knockback, ual2/LayToIdle | not played by the game yet |

`check_moves.py` reports, all meant: the staff's blow in `melee` (the library's own sword strike turns the arm 120
degrees in a frame), the smoke wisps of its own idle, the knockback of `fall_back` and `get_up`, and `in_hand` below
the floor (it hangs below the hand).

`game_ai_match` shows whether computer keepers get it and what it does (`by type` in its report):
`build/native-game-release/game_ai_match "$GAME" --level Caverns --minutes 60 --mod mods/plague-doctor`.

## What is still not right

- The springs move the cloth bones the model has - a cape, the robe's panels, a bell - but the robe itself is skinned
  to the hips and thighs, so it bends with the legs and does not swing on its own.
- The crow has no wing bones: it ruffles but cannot flap.
- The library's moves are made for a human of other proportions: the kneeling ones and the dance are a little stiff,
  and a dying doctor's censer goes into the floor under him.
- No normal map (above).
- Its model is the one built from the recorded inputs: the cloth, smoke, censer and crow
  springs as today's `retarget_ual.py` swings them, the walk 53 frames long (55 before); `check_moves.py` reports
  what it did before, a knee in `happy` in place of a smoke wisp.
