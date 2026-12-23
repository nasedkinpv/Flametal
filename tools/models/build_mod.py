#!/usr/bin/env python3
# A skinned-model mod built from its inputs, one command: its model (Data/Models/<mod>.glb) and its cards
# (textures/gui_creatures_evil_<mod>[-bg].png) made again from the original files its source/inputs.toml lists, by the
# stages its source/build.toml lists - always in this order, each optional:
#   prepare  the downloaded model made ready (prepare_model.py: scaled, stood on the floor, its clips dropped)
#   rig      its skinning put right, bones added (rig_edit.py with source/rig.py)
#   props    what it holds or lacks (add_prop.py: a designer's prop in a hand; add_chain.py: a whip, a ponytail)
#   moves    its animations (retarget_ual.py: its own clips and libraries'; keyframe_rig.py: keyed by hand; source/moves.py)
#   maps     its surface maps and occlusion (bake_ao.py, model_maps.py)
#   cards    its portrait and icon (creature_cards_render.py, creature_cards_compose.py)
#   check    its moves looked over (check_moves.py)
#   python3 tools/models/build_mod.py <mod> [--stages moves,maps] [--only walk,idle] [--out DIR] [--blender PATH] [--sources DIR]
# --out DIR: the model and cards written there instead of into the mod (a build to compare with what is shipped);
# --stages: those only (the work folder .cache/build/<mod>/ keeps what earlier stages made); --only: a few moves (passed
# to the moves stage's tool). Blender: $BLENDER, else the macOS app's, else `blender`.
#
# source/inputs.toml - one [[input]] table per original file:
#   key       the name build.toml refers to it by ({key} in a command)
#   name      what it is called in CREDITS.md          origin    where it came from (a URL, or "owner")
#   licence   its licence                              used_for  model | clips | prop | map
#   file      its file name                            sha256    its contents' hash (checked before a build)
#   kept      where it is kept (relative to the repository, or ~/...); else looked for by name in --sources / $MODEL_SOURCES
#             and .cache/model-sources
#   member    (optional) it is a zip: unpacked whole into the work folder, the build uses this file of it
#   asset     its name on the release the file's top-level `release = { repo, tag }` names: an input found nowhere above is
#             fetched from there (`gh release download`, gh's own login) into .cache/model-sources, its sha256 checked
# source/build.toml - [[stage]] tables in the order above: stage (its name), run (a command, or a list of them): a tool
# of tools/models and its arguments, with {key} for an input's file, {work} the work folder, {model} the model it makes,
# {textures} the cards' folder, {mod} the mod's folder; a .py that imports bpy runs in Blender, the rest in python3.
import hashlib, os, shlex, shutil, subprocess, sys, tomllib, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "tools", "models")
STAGES = ["prepare", "rig", "props", "moves", "maps", "cards", "check"]


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""): h.update(block)
    return h.hexdigest()


def find(inp, dirs, release):
    places = []
    if inp.get("kept"): places.append(os.path.expanduser(inp["kept"]) if inp["kept"].startswith("~") else os.path.join(ROOT, inp["kept"]))
    places += [os.path.join(d, inp["file"]) for d in dirs]
    for p in places:
        if os.path.isfile(p): return p
    if release and inp.get("asset"):              # fetched from the release, into the store
        store = os.path.join(ROOT, ".cache", "model-sources")
        os.makedirs(store, exist_ok=True)
        print("FETCH %-10s %s from %s %s" % (inp["key"], inp["asset"], release["repo"], release["tag"]), flush=True)
        r = subprocess.run(["gh", "release", "download", release["tag"], "--repo", release["repo"], "--pattern", inp["asset"],
                            "--dir", store, "--clobber"])
        got = os.path.join(store, inp["asset"])
        if r.returncode == 0 and os.path.isfile(got):
            if inp["asset"] != inp["file"]: os.replace(got, os.path.join(store, inp["file"])); got = os.path.join(store, inp["file"])
            return got
    sys.exit("input %s (%s) not found: looked in %s%s" % (inp["key"], inp["file"], ", ".join(places), ", and the release" if release else ""))


def blender(opt):
    for b in (opt.get("blender"), os.environ.get("BLENDER"), "/Applications/Blender.app/Contents/MacOS/Blender"):
        if b and os.path.exists(b): return b
    return "blender"


def main():
    argv = sys.argv[1:]
    if not argv or argv[0].startswith("-"): sys.exit(__doc__ or "usage: build_mod.py <mod> [--stages a,b] [--only m,m] [--out DIR]")
    mod = argv[0]
    opt = {argv[i][2:]: argv[i + 1] for i in range(1, len(argv) - 1, 2)}
    mod_dir = os.path.join(ROOT, "mods", mod)
    src = os.path.join(mod_dir, "source")
    build = tomllib.load(open(os.path.join(src, "build.toml"), "rb"))
    manifest = tomllib.load(open(os.path.join(src, "inputs.toml"), "rb"))
    inputs, release = manifest.get("input", []), manifest.get("release")
    work = os.path.join(ROOT, ".cache", "build", mod)
    os.makedirs(work, exist_ok=True)
    out = os.path.abspath(opt["out"]) if "out" in opt else None
    names = {
        "work": work, "mod": mod_dir,
        "model": os.path.join(out, mod + ".glb") if out else os.path.join(mod_dir, "Data", "Models", mod + ".glb"),
        "textures": os.path.join(out, "textures") if out else os.path.join(mod_dir, "textures"),
    }
    os.makedirs(os.path.dirname(names["model"]), exist_ok=True)
    os.makedirs(names["textures"], exist_ok=True)

    # The inputs: found, their hashes checked, a zip's member taken out.
    dirs = [d for d in (opt.get("sources"), os.environ.get("MODEL_SOURCES"), os.path.join(ROOT, ".cache", "model-sources")) if d]
    for inp in inputs:
        path = find(inp, dirs, release)
        got = sha256(path)
        if got != inp["sha256"]: sys.exit("input %s: %s has sha256 %s, not %s" % (inp["key"], path, got, inp["sha256"]))
        if inp.get("member"):                      # the archive unpacked whole (a glTF's .bin and pictures beside it)
            folder = os.path.join(work, "inputs", inp["key"])
            target = os.path.join(folder, inp["member"])
            if not os.path.isfile(target):
                with zipfile.ZipFile(path) as z: z.extractall(folder)
            path = target
        names[inp["key"]] = path
        print("INPUT %-10s %s" % (inp["key"], os.path.relpath(path, ROOT) if path.startswith(ROOT) else path))

    stages = build.get("stage", [])
    order = [STAGES.index(s["stage"]) for s in stages]
    if order != sorted(order): sys.exit("build.toml: stages out of order (%s)" % ", ".join(STAGES))
    want = set(opt["stages"].split(",")) if "stages" in opt else set(STAGES)
    for s in stages:
        if s["stage"] not in want: continue
        runs = s["run"] if isinstance(s["run"], list) else [s["run"]]
        for line in runs:
            words = [w.format(**names) for w in shlex.split(line)]
            if s["stage"] == "moves" and "only" in opt: words += ["--only", opt["only"]]
            tool = os.path.join(TOOLS, words[0])
            if "import bpy" in open(tool).read():
                cmd = [blender(opt), "-b", "--factory-startup", "-P", tool, "--"] + words[1:]
            else:
                cmd = [sys.executable, tool] + words[1:]
            print("STAGE %-8s %s" % (s["stage"], " ".join(shlex.quote(w) for w in words)), flush=True)
            log = os.path.join(work, "%s.log" % s["stage"])
            with open(log, "a") as f:
                r = subprocess.run(cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT)
            if r.returncode != 0: sys.exit("stage %s failed (%d): see %s" % (s["stage"], r.returncode, log))
            for l in open(log, errors="replace"):
                if l.startswith(("Traceback", "Error", "SLIDE", "FLIP", "SEAM", "INSIDE", "LIMP", "HUNCH", "NECK", "CHECKED")) or "Error:" in l:
                    print("  " + l.rstrip())
    print("MODEL", os.path.relpath(names["model"], ROOT), sha256(names["model"]) if os.path.isfile(names["model"]) else "(not made)")


if __name__ == "__main__":
    main()
