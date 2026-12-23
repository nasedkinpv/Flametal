# Imp triage / worker priorities

Enable **Imp triage** to try the [example](game.toml), or put a `[workers]`
table in your own mod's `game.toml`. It applies to all keepers' workers,
including converted Dwarves.

```toml
[workers]
idle = ["rescue", "dig", "corpse"]
drop = ["dig", "rescue", "corpse"]
```

**Idle**: the next time a worker needs work, try each named task in order. Here
it rescues a downed creature first, then digs or mines visible tags, then fetches
a corpse. No active job is interrupted.

**Drop**: on an ordinary hand drop, try the named tasks within two tiles
(Manhattan distance). Then try the usual nearest reachable local work.
If there is none, use the idle order across the map. A drop right beside a
dig site will not send the worker to a distant corpse first in this profile.

These are preferences, not an allowlist. If none works, the usual DK2 follow-ups
and groups still apply. Full cargo and special room drops keep their rules;
delivery, capacity, slot reservations, combat and flight are not configurable jobs.

Accepted names: `rescue` (fetch an unconscious creature for a lair or prison),
`corpse` (to a Graveyard), `dig` (including ore), `fog_dig` (unseen tags),
`claim` (floor), `convert_room`, `attack_floor`, `reinforce`, `repair`,
`collect_gold` (loose piles), `crate` (workshop order) and `loose_object` (books, specials, loose crates).

An omitted key inherits the previous mod's list for that context. An empty list
(`drop = []`, for example) restores its built-in mode, including
`[policy] workers_rescue_first` (default 1, which checks the whole map even on
a drop). An explicit non-empty list replaces that early rescue check for its
context. Unknown names, duplicates and non-string entries are errors.
