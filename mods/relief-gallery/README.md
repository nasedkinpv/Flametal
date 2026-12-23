# Relief Gallery

A small skirmish level for looking at the [relief](../relief/render.toml) mod: your heart on
claimed floor among pillars and wall seams of gold and gems, a block of rock and one of
impenetrable rock, reinforced walls with their torches, a Firefly and a Fairy. The other keeper is
walled off in the east.

```sh
python3 tools/native/run_level.py --level ReliefGallery --skirmish --mod relief-gallery --mod relief
```

Source: `source/ReliefGallery.toml` (hand-made), built by
`python3 tools/dk2map/dk2map.py build mods/relief-gallery/source/ReliefGallery.toml --game "$GAME" --out mods/relief-gallery/Data/editor/maps`.
