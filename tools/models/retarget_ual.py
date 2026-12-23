# A skinned creature's moves (the moves stage of a skinned creature mod; mods/MODELS.md): clips of humanoid
# animation libraries - Quaternius' Universal Animation Library 1 and 2 (CC0), or any rigs like them - put onto the
# model's own skeleton in Blender, each a glTF animation named as the game's move it plays (mods/MODELS.md), with secondary motion baked in.
#   Blender -b --factory-startup -P tools/models/retarget_ual.py -- <model.glb> <moves.py> <out.glb>
#       --library ual=<AnimationLibrary_Godot_Standard.glb> [--library ual2=<UAL2_Standard.glb>] [--only move,move]
#       [--library sty=<a.bvh,b.bvh | folder of .bvh>]   (motion capture: one actor's takes, each file a clip by its name;
#        a rest that does not face -y or stand on the floor is turned and lifted to)
#   KEEP_REST [bones] (or {library: [bones]}, each library its own): model bones that keep their own rest under the library's turn (a heeled foot keeps its pitch
#          where a flat-footed actor's foot would flatten it).
# moves.py (the model's own; mods/plague-doctor/source/moves.py is one) says how:
#   MAPS   {library: [(model bone, library bone)]}, parents before children: the bones that follow a library. Each
#          takes the library bone's turn from its rest, after its own rest is turned onto the library's - by the
#          bone's direction (to its first mapped child) and the character's front, so a forearm's twist carries over
#          too; the hips' rise and fall scaled by leg length. The first library is the one clips name by default.
#   HOLD   the model's own animation whose first frame is how it stands (else its bind pose): every bone a move
#          does not move stays so - its props, its cloth.
#   STANCE [bones] that move as the library's from the model's stance (HOLD) rather than from its rest: a hunched
#          back walks hunched, where from the rest it would walk as straight as the library's.
#   HELD   {group: [bones]}: bones kept as the model holds them (HOLD) unless a move names their group in `arms` -
#          a hand that holds a staff, a shield, a lantern.
#   FEET   (foot, foot): model bones whose planted steps measure a walk's pace.
#   SPRINGS [(bone, stiffness, damping[, "hang"])]: bones that lag behind their animated pose and settle - cloth,
#          a cape, a hanging censer ("hang": it swings to hang straight down) - simulated over the move and baked;
#          their lowest points kept above the floor (rig.lift). An overlay may set rig.hang[bone] (0..1) and
#          rig.stiff[bone] for a frame: a whip's lash posed along a crack by the overlay and chased tightly.
#   FPS    keys a second (24): every move is sampled so; a short clip played fast (a walk held to a quick pace) wants more.
#   ALWAYS [overlay, ...]: run on every move after its own overlay (a pet's life, a staff kept above the floor).
#   LAST   [overlay, ...]: as ALWAYS, after CLEAR and the moves' limits (a prop that CLEAR turned out of the body, then
#          kept out of the floor).
#   LIFT_DEGREES: how far a spring may turn in a frame to come to rest on the floor (a lash folding down: with
#          it set low the fold takes a few frames, a little under the floor meanwhile, rather than a snap).
#          LIFT_UNDER_DEGREES (60): the most when it is more than 0.008 under already.
#   GROUND [bones]: none of their points goes under the floor - the body is raised (a knee kneeling deeper than
#          the library's mannequin does); a move's "ground": "body" raises it by any of its bones but the springs'
#          (lying on its back, a library's mannequin lies flatter than the model).
#   MOVES  [{...}] each: name (the game's move), clips ["clip", "library/clip", (clip, from, to) as parts of one;
#          from == to holds that pose; (clip, from, to, "s") in seconds of it, a stretch of a long motion capture]
#          played one after another (none: as it stands), arms [HELD groups that move],
#          one of pace (tiles a second its planted foot should go back at its own speed: the base creature's
#          ArtResource dist / 4096 - the game plays a walk by the way gone, so its feet then keep to the floor;
#          with flight, the frames when both feet are up take that part of their time: a library's jog whose feet
#          go back fast but hangs long in the air comes down sooner, its steps shorter, its feet still kept),
#          seconds (its length) or stretch (times its own length); in_place (True: a walk's travel taken out and its
#          way turned to the front; "stand": a standing take's place and facing); limit (degrees, [bones]): turned no
#          faster a frame; still [bones] kept as it stands; once (played
#          once, not looped: die, cast, melee ...); overlay(rig, t, length, state): changes made on top each frame.
#          A loop's last part (SEAM_SECONDS, a move's "seam") eases into its first frame, so its seam does not jump (0:
#          none - a clip authored as a loop: on a short one, a walk played fast, the easing bends half its cycle); its
#          springs run it twice. seam_bones [bones]: the seam eased for these alone (an authored loop whose simulated
#          hair does not come round). springs [(bone, stiffness, damping[, "hang"])]: springs for this move alone, after
#          SPRINGS (hair that comes simulated in the model's own clips, swung here in a move made without them).
# Every bone is keyed every frame (the exporter drops what does not move). The model's own animations stay.
import bpy, sys, os, math, runpy
from mathutils import Matrix, Quaternion, Vector
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))          # model_common, for this and the mods' moves.py
from model_common import blend, save_glb

argv = sys.argv[sys.argv.index("--") + 1:]
model_glb, config, out_glb = argv[:3]
libs, only = {}, None
i = 3
while i < len(argv) - 1:
    if argv[i] == "--library": name, path = argv[i + 1].split("=", 1); libs[name] = path
    elif argv[i] == "--only": only = set(argv[i + 1].split(","))
    i += 2
cfg = runpy.run_path(config)
MAPS, HELD, MOVES = cfg["MAPS"], cfg.get("HELD", {}), cfg["MOVES"]
FEET, SPRINGS, ALWAYS = cfg.get("FEET"), cfg.get("SPRINGS", []), cfg.get("ALWAYS", [])
LAST = cfg.get("LAST", [])
FPS, SEAM = cfg.get("FPS", 24), cfg.get("SEAM_SECONDS", 0.3)   # keys a second (a walk played fast wants more)
GROUND = cfg.get("GROUND", [])
KEEP_REST = cfg.get("KEEP_REST", [])       # model bones that keep their own rest under the library's turn (a heeled foot)
LIFT = cfg.get("LIFT_DEGREES")         # how far a spring may turn in a frame to rest on the floor (else 90 hanging, 60)
LIFT_UNDER = cfg.get("LIFT_UNDER_DEGREES", 60.0)   # ... and when it is well under the floor already (a hand come down fast)
SPRING_TURN = cfg.get("SPRING_TURN_DEGREES")   # how far a spring may turn in a frame at all (else as fast as it swings)
default_lib = next(iter(MAPS))
ROOT = MAPS[default_lib][0][0]

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.render.fps = FPS
bpy.ops.import_scene.gltf(filepath=model_glb)
T = [o for o in bpy.context.scene.objects if o.type == 'ARMATURE'][0]
own = list(bpy.data.actions)
# Nothing of the model's own may play while its moves are posed (its idle's NLA track would pose it at the library's
# frame); each move is posed by hand, frame by frame, and keyed when it is done.
T.animation_data_create()
for tr in list(T.animation_data.nla_tracks): T.animation_data.nla_tracks.remove(tr)
T.animation_data.action = None
skin = [o for o in bpy.context.scene.objects if o.type == 'MESH' and o.vertex_groups]

# Each library: its armature, its clips, how its rest lies against the model's.
class Library: pass
L = {}
import os, glob
for name, path in libs.items():
    if name not in MAPS: continue
    before = set(bpy.data.actions); objs = set(bpy.context.scene.objects)
    lib = Library()
    lib.capture = not path.lower().endswith((".glb", ".gltf"))   # motion capture (BVH): its rest may face and stand anywhere
    if not lib.capture:
        bpy.ops.import_scene.gltf(filepath=path)
        lib.S = [o for o in bpy.context.scene.objects if o.type == 'ARMATURE' and o not in objs][0]
        for o in list(bpy.context.scene.objects):    # its mannequin goes
            if o not in objs and o.type == 'MESH': bpy.data.objects.remove(o, do_unlink=True)
        # each clip by its own name: Blender gives one already taken (another library's Walking_Woman) a ".001"
        import re as _re
        lib.clips = {_re.sub(r"\.\d{3}$", "", a.name.split("|")[-1]): a for a in bpy.data.actions if a not in before}
    else:                                            # motion capture: BVH files of one actor (a list, or a folder)
        files = sorted(glob.glob(os.path.join(path, "*.bvh"))) if os.path.isdir(path) else path.split(",")
        for k, f in enumerate(files):                # each its own clip, played on the first one's skeleton
            seen = set(bpy.context.scene.objects)
            bpy.ops.import_anim.bvh(filepath=f, axis_forward='-Z', axis_up='Y', use_fps_scale=True, global_scale=0.01,
                                    update_scene_fps=False, update_scene_duration=False)
            new = [o for o in bpy.context.scene.objects if o not in seen and o.type == 'ARMATURE'][0]
            act = new.animation_data.action; act.name = os.path.splitext(os.path.basename(f))[0]
            if k == 0: lib.S = new
            else: bpy.data.objects.remove(new, do_unlink=True)
        lib.clips = {a.name: a for a in bpy.data.actions if a not in before}
        print("BVH", name, sorted(lib.clips))
    lib.map = MAPS[name]
    L[name] = lib
missing = [n for n in MAPS if n not in L]
if missing: print("NOTE no file given for libraries", missing, "- their moves are skipped")

stand = {}                                           # each bone's pose as the model stands (HOLD's first frame)
stance = {}
if cfg.get("HOLD"):
    T.animation_data_create(); T.animation_data.action = bpy.data.actions[cfg["HOLD"]]
    bpy.context.scene.frame_set(int(bpy.data.actions[cfg["HOLD"]].frame_range[0]))
    stand = {pb.name: pb.matrix_basis.copy() for pb in T.pose.bones}
    stance = {pb.name: (T.matrix_world @ pb.matrix).copy() for pb in T.pose.bones}
    T.animation_data.action = None
    for pb in T.pose.bones: pb.matrix_basis = Matrix.Identity(4)
    bpy.context.view_layer.update()
STANCE = set(cfg.get("STANCE", [])) if stand else set()
Tw = T.matrix_world.copy(); Twi = Tw.inverted(); Tw_rot = Tw.decompose()[1]
held_all = {b for g in HELD.values() for b in g}

def frame_of(direction):
    """A rotation whose x is `direction` and whose y lies towards the character's front (-y), or up for a bone along it."""
    x = direction.normalized()
    ref = Vector((0, -1, 0)) if abs(x.y) < 0.8 else Vector((0, 0, 1))
    z = x.cross(ref).normalized(); y = z.cross(x)
    return Matrix((x, y, z)).transposed().to_quaternion()

def bind_world(arm, n): return arm.matrix_world @ arm.data.bones[n].matrix_local
for lib in L.values():
    # A motion capture's actor that does not face -y in its rest is turned to: by its feet (heel to toe). (A modelled
    # rig faces -y: its feet may turn out - a hoof, a duck foot - and must not turn it.)
    src = dict(lib.map)
    fwd = Vector((0, 0, 0))
    for foot in (FEET or ()) if lib.capture else ():
        for c, sname in lib.map:
            if T.data.bones[c].parent and T.data.bones[c].parent.name == foot and foot in src:
                d = (lib.S.matrix_world @ lib.S.data.bones[sname].head_local) - (lib.S.matrix_world @ lib.S.data.bones[src[foot]].head_local)
                fwd += Vector((d.x, d.y, 0))
    if fwd.length > 1e-6:
        angle = -math.pi / 2 - math.atan2(fwd.y, fwd.x)   # its feet's front onto -y
        angle = math.atan2(math.sin(angle), math.cos(angle))
        if abs(math.degrees(angle)) > 10:                # (a few degrees: feet turned out, not a turned rest)
            lib.S.matrix_world = Matrix.Rotation(angle, 4, 'Z') @ lib.S.matrix_world
            print("FACING library turned %.0f degrees to face -y" % math.degrees(angle))
            bpy.context.view_layer.update()
    mapped = [t for t, _ in lib.map]
    lib.src = dict(lib.map); lib.mapped = mapped
    child = {}
    for t in mapped:                                 # the first mapped bone right under it gives its direction
        for c in mapped:
            if T.data.bones[c].parent and T.data.bones[c].parent.name == t: child[t] = c; break
    lib.A, lib.Rt0, lib.Rs0 = {}, {}, {}
    for t in mapped:
        tw = (lambda n: stance[n]) if t in STANCE else (lambda n: bind_world(T, n))
        s = lib.src[t]
        lib.Rt0[t] = tw(t).to_quaternion()
        lib.Rs0[s] = bind_world(lib.S, s).to_quaternion()
        if t in child:
            dt = tw(child[t]).to_translation() - tw(t).to_translation()
            ds = bind_world(lib.S, lib.src[child[t]]).to_translation() - bind_world(lib.S, s).to_translation()
            lib.A[t] = frame_of(ds) @ frame_of(dt).inverted()   # the model's rest frame onto the library's
    for t in mapped:                                 # an end bone turns as its parent was turned
        if t not in lib.A: lib.A[t] = lib.A[T.data.bones[t].parent.name]
    for t in (KEEP_REST.get(name, []) if isinstance(KEEP_REST, dict) else KEEP_REST):   # its own rest kept: the library's turn from its rest, as it is
        if t in lib.A: lib.A[t] = Quaternion()
    lib.root_t, lib.root_s = lib.map[0]
    foot_t = FEET[0] if FEET else mapped[-1]
    lib.ratio = (bind_world(T, lib.root_t).to_translation().z - bind_world(T, foot_t).to_translation().z) / \
                (bind_world(lib.S, lib.root_s).to_translation().z - bind_world(lib.S, lib.src.get(foot_t, lib.root_s)).to_translation().z)
    lib.pel_rest = bind_world(T, lib.root_t).to_translation(); lib.hip_rest = bind_world(lib.S, lib.root_s).to_translation()
    # Its rest may not stand on the floor (a capture's skeleton has its hips at the origin, its feet below, while its
    # takes stand on the capture's floor at 0): then its hips' rest height is their height over its feet and toes.
    feet_s = [lib.src[f] for f in (FEET or ()) if f in lib.src] + [lib.src[c] for c in mapped for f in (FEET or ())
                                                                   if T.data.bones[c].parent and T.data.bones[c].parent.name == f]
    if feet_s and lib.capture:                       # (a modelled rig stands on its floor: its toes' joints may be well up)
        floor_rest = min(bind_world(lib.S, n).to_translation().z for n in feet_s)
        hips_up = lib.hip_rest.z - floor_rest
        if abs(floor_rest) > 0.1 * hips_up:
            lib.hip_rest = Vector((lib.hip_rest.x, lib.hip_rest.y, hips_up))
            print("FLOOR library's rest stands %.3f under its floor: hips taken %.3f over it" % (-floor_rest, hips_up))
    lib.S.animation_data_create()

# Each bone's own vertices, a few of them: those furthest out every way, in its own space - its lowest point in any
# pose is among them (a staff's foot, its crook lying down, a toe): rig.lowest().
dirs = [Vector((x, y, z)).normalized() for x in (-1, 0, 1) for y in (-1, 0, 1) for z in (-1, 0, 1) if (x, y, z) != (0, 0, 0)]
own_points, extremes = {}, {}
for o in skin:
    names = {g.index: g.name for g in o.vertex_groups}
    for v in o.data.vertices:
        for g in v.groups:
            if g.weight >= 0.5 and names[g.group] in T.data.bones:
                own_points.setdefault(names[g.group], []).append(Twi @ (o.matrix_world @ v.co))
for n, pts in own_points.items():
    inv = T.data.bones[n].matrix_local.inverted()
    local = [inv @ p for p in pts]
    extremes[n] = [max(local, key=lambda q: q.dot(d)) for d in dirs]
lowest_local = {n: min(pts, key=lambda q: (T.data.bones[n].matrix_local @ q).z) for n, pts in extremes.items()}   # at rest
height = max((o.matrix_world @ v.co).z for o in skin for v in o.data.vertices)

class Rig:
    """What an overlay works with: bones by name, world space (Blender's: +x the character's left, -y its front, +z up)."""
    height = height                                  # the model's top at rest, tiles
    # Set by an overlay for this frame (cleared before each): a spring's share of hanging (0: it chases the pose
    # the overlay gave its bone - a lash cracked along a line; 1: it hangs; else its SPRINGS entry's), and its
    # stiffness times this (its damping times the root, so it settles alike).
    hang, stiff = {}, {}
    def update(self): bpy.context.view_layer.update()
    def world(self, bone): return Tw @ T.pose.bones[bone].matrix
    def rest(self, bone): return Tw @ T.data.bones[bone].matrix_local
    def parent(self, bone): return T.data.bones[bone].parent.name if T.data.bones[bone].parent else None
    def points(self, bone): return [Tw @ p for p in own_points.get(bone, [])]   # its own vertices at rest, world
    def stance(self, bone): return stance.get(bone, self.rest(bone))
    def head(self, bone): return self.world(bone).to_translation()
    def lowest(self, bone):                          # its lowest point as it is posed now
        m = Tw @ T.pose.bones[bone].matrix
        return min((m @ q for q in extremes[bone]), key=lambda p: p.z)
    def place(self, bone, world):                    # the bone where `world` puts it (its children follow)
        T.pose.bones[bone].matrix = Twi @ world; self.update()
    def turn(self, bone, axis, degrees, about=None): # turned about a world axis through its head (or `about`)
        if abs(degrees) < 1e-6: return
        w = self.world(bone); p = about if about is not None else w.to_translation()
        r = Matrix.Rotation(math.radians(degrees), 4, Vector(axis))
        self.place(bone, Matrix.Translation(p) @ r @ Matrix.Translation(-p) @ w)
    def aim(self, bone, point_from, point_to, about=None):   # turned so the point `point_from` goes towards `point_to`
        p = about if about is not None else self.head(bone)
        a, b = point_from - p, point_to - p
        if a.length < 1e-6 or b.length < 1e-6: return
        q = a.rotation_difference(b)
        w = self.world(bone)
        self.place(bone, Matrix.Translation(p) @ q.to_matrix().to_4x4() @ Matrix.Translation(-p) @ w)
    def shift(self, bone, offset):                   # moved by a world offset (its children with it)
        self.place(bone, Matrix.Translation(Vector(offset)) @ self.world(bone))
    def lift(self, bone, floor=0.004, most=60.0, toward=(0, -1, 0)):  # turned about its head (by `most` degrees at
        if bone not in extremes: return              # most) so its lowest point is not under the floor; it leans out
        low, g = self.lowest(bone), self.head(bone)  # the way it already leans, or `toward` when it hangs straight
        v = low - g; r = v.length
        if low.z >= floor: return
        out = Vector((v.x, v.y, 0))
        out = out + Vector(toward).normalized() * max(0.0, 0.5 * r - out.length)   # no flip from side to side
        out.normalize()
        drop = min(max(g.z - floor, 0.0), r)         # as far down as it may reach (its head under the floor: laid
                                                     # flat there, no deeper - a lash's next bone starts as deep)
        flat = math.sqrt(max(r * r - drop * drop, 0.0))
        want = out * flat - Vector((0, 0, drop))
        q = v.rotation_difference(want)
        if math.degrees(q.angle) > most:             # no more than `most`: a panel under a body lying on it stays there
            q = Quaternion(q.axis, math.radians(most))
        w = self.world(bone)
        self.place(bone, Matrix.Translation(g) @ q.to_matrix().to_4x4() @ Matrix.Translation(-g) @ w)
    def scale(self, bone, k):
        w = self.world(bone); loc, rot, sc = w.decompose()
        self.place(bone, Matrix.LocRotScale(loc, rot, sc * k))
rig = Rig()

def solve(lib, act, frame, arms=(), still=(), fix=None):
    """The model posed as `lib`'s clip `act` at `frame` (None: as it stands). `fix` (in_place): the clip's travel
    taken out and its way turned onto the model's front."""
    if act is not None:
        lib.S.animation_data.action = act
        bpy.context.scene.frame_set(int(frame), subframe=frame - int(frame))
    for pb in T.pose.bones: pb.matrix_basis = stand.get(pb.name, Matrix.Identity(4)).copy()   # every bone from its stance, each frame
    rig.update()
    if act is None: return
    moving = {b for g in arms for b in HELD.get(g, [])}
    for t in lib.mapped:
        if (t in held_all and t not in moving) or t in still: continue
        s = lib.src[t]
        Rs = (lib.S.matrix_world @ lib.S.pose.bones[s].matrix).to_quaternion()
        if fix: Rs = fix[0] @ Rs
        Rt = Rs @ lib.Rs0[s].inverted() @ lib.A[t] @ lib.Rt0[t]
        pb = T.pose.bones[t]
        loc, _, sc = pb.matrix.decompose()
        if t == lib.root_t:
            hip = (lib.S.matrix_world @ lib.S.pose.bones[s].matrix).to_translation()
            if fix:                                  # where it would be on its way, taken out; turned to the front
                yaw, start, per_frame, f_start = fix
                hip = yaw @ (hip - start - per_frame * (frame - f_start)) + Vector((lib.hip_rest.x, lib.hip_rest.y, start.z))
            loc = Twi @ (lib.pel_rest + (hip - lib.hip_rest) * lib.ratio)
        pb.matrix = Matrix.LocRotScale(loc, Tw_rot.inverted() @ Rt, sc)
        rig.update()

def travel(lib, act, f0, f1, mode=True):
    """What takes a clip's travel out (a capture walks across its room): its root's way from f0 to f1, a frame's
    share of it, and the turn putting that way onto the model's front (-y). mode "stand": a capture standing about
    somewhere in its room - its root's mean place taken out, its facing (its root's front) turned onto -y."""
    lib.S.animation_data.action = act
    root = lib.src[lib.root_t]
    if mode == "stand":
        n = 12; mean = Vector((0, 0, 0)); front = Vector((0, 0, 0))
        for k in range(n):
            f = f0 + (f1 - f0) * k / (n - 1)
            bpy.context.scene.frame_set(int(f), subframe=f - int(f))
            m = lib.S.matrix_world @ lib.S.pose.bones[root].matrix
            mean += m.to_translation() / n
            front += (m.to_quaternion() @ lib.Rs0[root].inverted()) @ Vector((0, -1, 0))
        front.z = 0
        yaw = Quaternion((0, 0, 1), -math.pi / 2 - math.atan2(front.y, front.x)) if front.length > 1e-6 else Quaternion()
        return (yaw, mean, Vector((0, 0, 0)), f0)
    bpy.context.scene.frame_set(int(f0), subframe=f0 - int(f0)); a = (lib.S.matrix_world @ lib.S.pose.bones[root].matrix).to_translation()
    bpy.context.scene.frame_set(int(f1), subframe=f1 - int(f1)); b = (lib.S.matrix_world @ lib.S.pose.bones[root].matrix).to_translation()
    d = b - a; d.z = 0
    if d.length < 1e-6: return None
    yaw = Quaternion((0, 0, 1), -math.pi / 2 - math.atan2(d.y, d.x))   # d turned onto -y
    return (yaw, a, d / max(f1 - f0, 1e-6), f0)

def segments(move):
    """Each clip of a move: "name", "library/name", (name, from, to) as parts of it, or (name, from, to, "s") in
    seconds of it (a stretch of a long capture)."""
    out = []
    for c in move.get("clips", []):
        unit = None
        if isinstance(c, str): name, a, b = c, 0.0, 1.0
        elif len(c) == 4: name, a, b, unit = c
        else: name, a, b = c
        lib_name, clip = name.split("/", 1) if "/" in name else (default_lib, name)
        if lib_name not in L: return None
        act = L[lib_name].clips[clip]
        f0, f1 = act.frame_range
        if unit == "s": fa, fb = f0 + a * FPS, f0 + b * FPS
        else: fa, fb = f0 + (f1 - f0) * a, f0 + (f1 - f0) * b
        fix = travel(L[lib_name], act, fa, fb, move["in_place"]) if move.get("in_place") else None
        out.append((L[lib_name], act, fa, fb, fix))
    return out

def at(segs, s):                                     # library, clip, frame `s` frames into the move, and its fix
    for lib, act, f0, f1, fix in segs:
        if s <= f1 - f0 + 1e-6: return lib, act, f0 + s, fix
        s -= f1 - f0
    lib, act, f0, f1, fix = segs[-1]; return lib, act, f1, fix

def pose_at(move, segs, s):
    if segs:
        lib, act, frame, fix = at(segs, s)
        solve(lib, act, frame, move.get("arms", []), move.get("still", ()), fix)
    else: solve(None, None, 0)

def pace(move, segs):
    """Tiles a second its planted foot goes back at the clip's own speed (the median over the frames it is down), and
    for each frame of the clip whether a foot is down."""
    length = sum(seg[3] - seg[2] for seg in segs)
    step = 0.25 if length < 120 else 1.0             # a short run's foot is down a few frames: look between them
    track = []
    for i in range(int(length / step) + 1):
        pose_at(move, segs, i * step)
        track.append([rig.head(f) for f in FEET])
    low = min(min(p.z for p in fr) for fr in track)
    speeds = sorted(abs(track[i + 1][k].y - track[i - 1][k].y) / (2 * step) * FPS
                    for i in range(1, len(track) - 1) for k in (0, 1)
                    if max(track[j][k].z for j in (i - 1, i, i + 1)) <= low + 0.01)
    whole = int(1 / step)
    down = [min(p.z for p in fr) <= low + 0.012 for fr in track[::whole]]
    return (speeds[len(speeds) // 2] if speeds else 1.0), down

def warp(down, keep):
    """Clip time against move time when the frames with both feet off the floor take `keep` of their time: [(clip
    frame, move time in clip frames)] - a run whose planted feet go back fast but which hangs in the air long (a
    library's jog) keeps its feet on the floor and comes down sooner."""
    out, d = [(0.0, 0.0)], 0.0
    for j in range(len(down) - 1):
        d += 1.0 if (down[j] or down[j + 1]) else keep
        out.append((float(j + 1), d))
    return out

# Springs: each bone's world turn chases its animated one (stiffness, damping), a "hang" one chases hanging down.
class Spring:
    def __init__(self, bone, k, c, hang=False): self.bone, self.k, self.c, self.hang = bone, k, c, hang; self.reset()
    def reset(self): self.q = None; self.w = Vector((0, 0, 0)); self.out = None; self.prev = None
def run_springs(springs, dt, floor=True):
    for s in springs:                                # parents first: each sees its parent's lag
        w = rig.world(s.bone); loc, target, sc = w.decompose()
        share = rig.hang.get(s.bone, 1.0 if s.hang else 0.0)
        if share > 0:                                # its own down (towards its lowest point) turned to hang straight
            down = lowest_local[s.bone].normalized() if s.bone in lowest_local and lowest_local[s.bone].length > 1e-6 else Vector((0, 1, 0))
            tail = (target @ down).normalized()
            hung = tail.rotation_difference(Vector((0, 0, -1))) @ target if tail.z > -0.999 else target
            target = target.slerp(hung, min(share, 1.0))
        if s.q is None: s.q = target.copy()
        k = s.k * rig.stiff.get(s.bone, 1.0); c = s.c * math.sqrt(rig.stiff.get(s.bone, 1.0))
        for _ in range(4):
            h = dt / 4
            err = target @ s.q.inverted()
            if err.w < 0: err.negate()
            axis, ang = err.to_axis_angle()
            s.w += (axis * ang * k - s.w * c) * h
            if s.w.length > 1e-9: s.q = Quaternion(s.w.normalized(), s.w.length * h) @ s.q
            s.q.normalize()
        # What is drawn is its direction; its turn about its own length is carried on from the frame before by the
        # least turn (a spring's own twist drifts, an animated one's can jump half round when the bone swings far
        # from where its parent holds it - unseen on a round lash, but check_moves sees it).
        along = Vector((0, 1, 0))
        dq = s.q @ along
        if s.out is None:
            dt_ = target @ along
            s.out = dt_.rotation_difference(dq) @ target if dt_.dot(dq) > -0.999 else s.q.copy()
        else:
            s.prev = s.out.copy()
            new = ((s.out @ along).rotation_difference(dq) @ s.out).normalized()
            turn = math.degrees(s.out.rotation_difference(new).angle)
            if SPRING_TURN and turn > SPRING_TURN:      # no faster than this a frame (a lash flung, a ponytail as the head hits)
                new = s.out.slerp(new, SPRING_TURN / turn)
            s.out = new
        rig.place(s.bone, Matrix.LocRotScale(loc, s.out, sc))
        if floor is True or (floor == "hang" and s.hang):   # cloth and chains lie on the floor, not through it ...
            before = rig.world(s.bone).to_quaternion()
            most = LIFT if LIFT else (90 if s.hang else 60)
            if SPRING_TURN and s.prev is not None:          # what it turned this frame counts against both limits ...
                most = max(8.0, min(most, SPRING_TURN + 12 - math.degrees(s.prev.rotation_difference(before).angle)))
            if s.bone in extremes and rig.lowest(s.bone).z < -0.008: most = LIFT_UNDER   # ... unless it is well under the floor
            rig.lift(s.bone, most=most)
            after = rig.world(s.bone).to_quaternion()
            if before.rotation_difference(after).angle > 1e-4:   # ... and stay lain there: the spring is where it lies,
                s.q = after.copy(); s.out = after.copy(); s.w *= 0.5   # slowed by the floor (not popped up and down)

BODY = [n for n in extremes if n not in {sp[0] for sp in SPRINGS}]   # "ground": "body" - all of it but what swings

# CLEAR [(upper arm, [its bones])], CLEAR_BODY [bones]: each frame the skinned mesh is looked at, and an arm whose
# vertices (of those bones) are inside the faces of the body's (of CLEAR_BODY) is turned out about its upper arm's head
# until it is clear, by CLEAR_DEGREES (20) at most - a forearm through a thigh, a hand through a hip. Contact stays.
CLEAR, CLEAR_BODY = cfg.get("CLEAR", []), set(cfg.get("CLEAR_BODY", []))
if CLEAR:
    from mathutils.bvhtree import BVHTree
    clear_mesh = max(skin, key=lambda o: len(o.data.vertices))
    _names = {g.index: g.name for g in clear_mesh.vertex_groups}
    _dom = []
    for v in clear_mesh.data.vertices:
        gs = sorted(((g.weight, _names[g.group]) for g in v.groups), reverse=True)
        _dom.append((gs[0][1] if gs else "", {n for w, n in gs if w > 0.05}))
    clear_arms = [(upper, [i for i, (d, ws) in enumerate(_dom) if d in bones and not (ws & CLEAR_BODY)]) for upper, bones in CLEAR]
    clear_faces = [list(p.vertices) for p in clear_mesh.data.polygons if all(_dom[i][0] in CLEAR_BODY for i in p.vertices)]
def clear_of_body(state):
    before = {upper: rig.world(upper).to_quaternion() for upper, _ in clear_arms}
    for _ in range(4):
        dg = bpy.context.evaluated_depsgraph_get()
        e = clear_mesh.evaluated_get(dg); me = e.to_mesh()
        pts = [e.matrix_world @ v.co for v in me.vertices]; e.to_mesh_clear()
        tree = BVHTree.FromPolygons(pts, clear_faces)
        moved = False
        for upper, idx in clear_arms:
            deepest, at = 0.002, None
            for i in idx:
                hit = tree.find_nearest(pts[i], 0.06)
                if hit[0] is not None:
                    d = -(pts[i] - hit[0]).dot(hit[1])
                    if d > deepest: deepest, at = d, (pts[i], hit[1])
            if at is None: continue
            S = rig.head(upper); lever = at[0] - S; axis = lever.cross(at[1])
            if axis.length < 1e-6 or lever.length < 1e-3: continue
            rig.turn(upper, axis.normalized(), min(cfg.get("CLEAR_DEGREES", 20.0), math.degrees(deepest / lever.length) * 1.3)); moved = True
        if not moved: break
    for upper, q0 in before.items():               # the turn out changes by 10 degrees a frame at most (no jump as a
        corr = rig.world(upper).to_quaternion() @ q0.inverted()   # contact begins or ends: a few frames instead)
        prev = state.get(("clear", upper), Quaternion())
        ang = math.degrees(prev.rotation_difference(corr).angle)
        if ang > 10.0: corr = prev.slerp(corr, 10.0 / ang)
        state[("clear", upper)] = corr
        loc, _, sc = rig.world(upper).decompose()
        rig.place(upper, Matrix.LocRotScale(loc, corr @ q0, sc))
made = []
for move in MOVES:
    name = move["name"]
    if only and name not in only: continue
    segs = segments(move) if move.get("clips") else []
    if segs is None: print("SKIP", name, "(its library was not given)"); continue
    length = sum(seg[3] - seg[2] for seg in segs)    # library frames
    T.animation_data.action = None
    timing = None                                    # (clip frame, move time) pairs when the airborne part is shortened
    if "pace" in move:
        v, down = pace(move, segs); k = v / move["pace"]
        print("PACE", name, "%.3f tiles/s at its own speed, stretched x%.2f to %.3f" % (v, k, move["pace"]))
        if "flight" in move:
            timing = warp(down, move["flight"])
            print("FLIGHT", name, "%d of %d clip frames with both feet up, kept at x%.2f" % (sum(1 for j in range(len(down) - 1) if not (down[j] or down[j + 1])), len(down) - 1, move["flight"]))
    elif "seconds" in move:
        k = move["seconds"] * FPS / length if length > 1e-6 else 1.0
    else:
        k = move.get("stretch", 1.0)
    span_clip = timing[-1][1] if timing else length  # its length in move time (clip frames)
    frames = int(round(span_clip * k)) if length > 1e-6 else int(round(move.get("seconds", 2.0) * FPS))
    def clip_at(i):                                  # the clip frame shown at move frame i
        if length <= 1e-6: return 0.0
        d = i / k
        if not timing: return d
        for (a, da), (b, db) in zip(timing, timing[1:]):
            if db >= d: return a + (b - a) * (d - da) / max(db - da, 1e-9)
        return timing[-1][0]
    looped = not move.get("once", False)
    springs = [Spring(*s) for s in SPRINGS + list(move.get("springs", []))]   # a move's own on top (below)
    first, baked = None, []
    for lap in (0, 1) if looped else (1,):           # a loop's springs run it once unrecorded, to come round settled
        state = {}
        for i in range(frames + 1):
            pose_at(move, segs, clip_at(i))
            t, span = i / FPS, frames / FPS
            rig.hang.clear(); rig.stiff.clear()
            if "overlay" in move: move["overlay"](rig, t, span, state)
            for o in ALWAYS: o(rig, t, span, state, move)
            if CLEAR and move.get("floor", True) is True and move.get("clear", True): clear_of_body(state)
            if "limit" in move:                          # bones turned no faster than this a frame, all told (a library's strike
                deg, names = move["limit"]                # turns its hand 88 degrees in one: its fingers flip round)
                for b in names:
                    q = rig.world(b).to_quaternion()
                    if b in state.get("_limit", {}):
                        p = state["_limit"][b]; turn = math.degrees(p.rotation_difference(q).angle)
                        if turn > deg:
                            q = p.slerp(q, deg / turn); loc, _, sc = rig.world(b).decompose()
                            rig.place(b, Matrix.LocRotScale(loc, q, sc))
                    state.setdefault("_limit", {})[b] = q
            for o in LAST: o(rig, t, span, state, move)  # after the clearance and the limits (a prop kept off the floor)
            ground = BODY if move.get("ground") == "body" else GROUND
            if move.get("floor", True) is True and ground:   # a knee or a toe through the floor: the whole body raised
                under = min(rig.lowest(b).z for b in ground)
                if under < 0.0: rig.shift(ROOT, (0, 0, -under))
            run_springs(springs, 1.0 / FPS, move.get("floor", True))
            if lap == 0: continue
            if i == 0: first = {pb.name: pb.matrix_basis.copy() for pb in T.pose.bones}
            n = int(move.get("seam", SEAM) * FPS)
            if looped and i > frames - n and n > 0:  # the seam: eased into the first frame
                u = (i - (frames - n)) / n; u = u * u * (3 - 2 * u)
                for pb in T.pose.bones:
                    if "seam_bones" not in move or pb.name in move["seam_bones"]: pb.matrix_basis = blend(pb.matrix_basis, first[pb.name], u)
            baked.append({pb.name: pb.matrix_basis.copy() for pb in T.pose.bones})
    new = bpy.data.actions.new(name)                 # keyed only now: an action playing while it was posed would pose it
    T.animation_data.action = new
    for i, pose in enumerate(baked):
        for pb in T.pose.bones:
            pb.rotation_mode = 'QUATERNION'
            pb.matrix_basis = pose[pb.name]
            pb.keyframe_insert("rotation_quaternion", frame=i)
            pb.keyframe_insert("location", frame=i)
            pb.keyframe_insert("scale", frame=i)
    T.animation_data.action = None
    made.append(name)
    print("MADE", name, frames + 1, "frames, %.2f s" % (frames / FPS))

for lib in L.values():                               # the libraries go; the model's own actions and the new ones stay
    for a in lib.clips.values(): bpy.data.actions.remove(a)
    bpy.data.objects.remove(lib.S, do_unlink=True)
save_glb(out_glb, T)                                 # each action its own glTF animation
print("ACTIONS", [a.name for a in bpy.data.actions])
