# Kingsdeep

A long skirmish on 192x192 for you and one ally, made for digging and building - and for trying
new rooms and mechanics mods over many hours.

**You** (House Ember, player 3) start in the south-west in a cavern of rock with gold in its
walls, a heart, a tile of floor round it and imps; **your ally** (House Ashen, player 4) is your
mirror in the south-east. The map is the game's own kind: chambers of rock in undiggable stone,
joined by necks of rock or gold - you dig to everything. Nearest you: a portal, gold seams, a
goblins' den and a henhouse; then a library with a Warlock, a hero post, a training hall, a bile
demon's pit. A river of lava crosses the middle (a few stone bridges; build more); the drowned
west and east are seas whose chambers are islands; far out, secrets walled in undiggable rock -
a vampire's crypt, a fallen angel's temple, the rogues' casino, old baths and a club, a
salamanders' forge. Every other chamber holds something: seams, gems, a pond round an island,
lava, a cave with a neutral or a hero, a mana vault.

**The Crown** (player 5) starts in a great cavern at the top centre: a bare heart and imps, and
round it **King Reginald** (level 10), the Lord of the Land, three princes, the royal guard,
knights and archers. Its computer keeper digs and builds the citadel as the game goes; hero
forts stand on the ways to it. Kill the king's court and break that heart to win.

**Set-up:** turn on Kingsdeep in Options and mods (Bathhouse and Strip Club come with it), pick
`Kingsdeep` on the Skirmish tab, put yourself and House Ashen in **Team 1**, and pick the
Crown's difficulty. With Hero Keeper on, giving the Crown the Heroes side lets its portal bring
heroes too (it starts without one).

```sh
python3 tools/native/run_level.py --level Kingsdeep --skirmish --computer 4 --computer 5 --teams 3+4 --mod kingsdeep
```

**Source:** `source/make.py` writes `source/Kingsdeep.toml` from a BSP layout in the game's own style, by the rules of
[the map guide](../../docs/MAPS.md) ("Generated maps"):

```sh
python3 mods/kingsdeep/source/make.py
python3 tools/dk2map/preview.py mods/kingsdeep/source/Kingsdeep.toml .cache/dk2map/kingsdeep.png
python3 tools/dk2map/dk2map.py build mods/kingsdeep/source/Kingsdeep.toml --game "$GAME" --mod mods/bathhouse --mod mods/stripclub --out .cache/dk2map/kingsdeep
```

Checked: the map compiles and loads with the engine, every creature stands on open ground, the
Crown's computer keeper starts building. Not yet checked: a full game to the end, and how
soon the Crown's computer keeper marches south.
