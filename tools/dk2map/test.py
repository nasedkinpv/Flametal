"""Integration test: python3 tools/dk2map/test.py GAME [dk2map_native]. Writes only under .cache/."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib

from dk2map import ROOT, catalog, compile_map


def expect(cmd, ok=True):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if (p.returncode == 0) != ok:
        raise AssertionError(f"{cmd}: exit {p.returncode}\n{p.stdout}")
    return p.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("game", type=Path)
    built = [ROOT/"build/native-game-release/dk2map_native", ROOT/"build/map-tools/dk2map_native"]
    ap.add_argument("native", type=Path, nargs="?", default=next((p for p in built if p.exists()), built[0]))
    a = ap.parse_args()
    mod = ROOT/"mods/velvet-aqueduct"
    source = mod/"source/VelvetAqueduct.toml"
    maps = mod/"Data/editor/maps"
    mods = [ROOT/"mods/bathhouse", ROOT/"mods/stripclub"]
    banks = catalog(a.native, a.game, mods)
    with source.open("rb") as f:
        spec = tomllib.load(f)
    # What the shipped package must hold, read off the plan: each mod room's owner, size and corner.
    rows = [r for r in spec["grid"].splitlines() if r]
    expected = [f"{len(spec['spawns'])} starting creatures"]
    for ch, (terrain, owner) in spec["legend"].items():
        if terrain in ("Bathhouse", "Strip Club"):
            cells = [(x, y) for y, r in enumerate(rows) for x, c in enumerate(r) if c == ch]
            if cells:  # the first room of that letter, as the native verifier names it
                expected.append(f"{owner}: {terrain} ({sum(1 for p in cells if abs(p[0] - cells[0][0]) < 8 and abs(p[1] - cells[0][1]) < 8)} tiles) at {cells[0][0]},{cells[0][1]}")
    # Input validation happens before packaging.
    for change, why in [({"triggers": []}, "unsupported fields"), ({"name": "../escape"}, "unsafe level name"),
                        ({"grid": spec["grid"].replace("X", ".", 1)}, "perimeter"),
                        ({"spawns": [["Imp", 3, 0, 0, 1]]}, "blocked")]:
        try:
            compile_map(spec | change, banks)
        except ValueError as exc:
            assert why in str(exc), str(exc)
        else:
            raise AssertionError(f"accepted {why}")
    scratch = ROOT/".cache/dk2map"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as tmp:
        out = Path(tmp)/"maps"
        cmd = [sys.executable, ROOT/"tools/dk2map/dk2map.py", "build", source, "--native", a.native,
               "--game", a.game, "--out", out, "--mod", mods[1], "--mod", mods[0]]
        assert f"dry route segments: {sum(len(r) - 1 for r in spec.get('route', []))}" in expect(cmd)
        assert "output already exists" in expect(cmd, False)
        assert len(list(out.iterdir())) == 6
        for part in maps.iterdir():
            assert (out/part.name).read_bytes() == part.read_bytes(), part
        # Check the package as shipped with reversed dependencies, not just freshly compiled IDs.
        verify = [a.native, "verify", a.game, maps, spec["name"], "1"]
        for order in (mods, mods[::-1]):
            world = expect(verify + order)
            for room in expected:
                assert room in world, world
        assert "missing terrain 'Strip Club'" in expect(verify + mods[:1], False)  # named in the map, built or not
        assert "missing terrain 'Bathhouse'" in expect(verify + mods[1:], False)
        # A route to an isolated, dry floor tile must fail in the native pathfinder.
        rows = spec["grid"].splitlines()
        for y in range(2,5):
            row = list(rows[y])
            row[2:5] = "%.%" if y == 3 else "%%%"
            rows[y] = "".join(row)
        probe = Path(tmp)/"sealed.toml"
        src = source.read_text()
        start = src.index("route = ")
        end = src.index("\n", start)
        to = spec["route"][0][0]  # a sealed tile to the plan's own first waypoint
        probe.write_text((src[:start] + f"route = [[[3,3],[{to[0]},{to[1]}]]]" + src[end:]).replace(spec["grid"], "\n".join(rows)+"\n"))
        cmd[3] = probe
        cmd[cmd.index("--out")+1] = Path(tmp)/"rejected"
        assert "no dry route" in expect(cmd, False)
        assert not (Path(tmp)/"rejected").exists()
    print("dk2map: input, paths, six reproducible files, two load orders, two missing-mod cases OK")


if __name__ == "__main__":
    main()
