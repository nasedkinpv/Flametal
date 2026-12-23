# A skinned creature's moves keyed by hand, for any rig - a four-legged beast, a legless blob, a dragon - with no
# animation library to take them from (retarget_ual.py puts a humanoid library onto a humanoid). Each move is poses at
# times, eased one into the next, with procedural layers on top (an overlay a frame: planted hands, a breath, a
# shake), springs that lag and settle (a belly, jowls, a chain, a tail) and nothing under the floor; baked to a glTF
# animation named as the game's move it plays (mods/MODELS.md).
#   Blender -b --factory-startup -P tools/models/keyframe_rig.py -- <model.glb> <moves.py> <out.glb> [--only move,move]
#       [--poses 1]   (also every POSES entry as a one-frame animation "pose:<name>", to look at with move_sheet_render.py)
# moves.py (the model's own; mods/modern-bile-demon/source/moves.py is one) - its folder is on the import path, so it
# may import its mod's rig.py (BONES) and tools/models' own modules (rig_motion):
#   BONES  {alias: bone}: names for the rig's bones (an automatic rig's Bone_007 ...). Every bone below may be an alias.
#   POSES  {name: pose}. A pose is {bone: turn} - a turn (x, y, z) in degrees about the CHARACTER's axes as they are at
#          rest (+x its left, +y its back, +z up: +x tips an upright bone forward, +z turns it to its left), carried by
#          the bone's parent - or {bone: {"r": (x, y, z), "t": (dx, dy, dz) tiles, "s": k}}; "_from": [pose, ...] adds
#          others under it. Poses add up (turns as angles, moves as offsets, scales multiply).
#   BASE   a pose under every move (a T-posed model's arms let down), unless a move says "base": None or another.
#   MOVES  [{...}] each: name (the game's move; "dance.boom" a variant), seconds, once (not looped: die, cast ...),
#          keys [(t 0..1 of the move, pose | name | [name or pose or (name, weight) ...], ease)] - ease of the stretch
#          after the key: "smooth" (default: through the keys without stopping, Catmull-Rom), "ease" (stopping at both
#          keys), "in", "out", "linear", "hold" (kept to the next key); a loop's keys wrap round. overlay(rig, t, length,
#          state) changes the pose on top each frame (state: a dict kept over the move's frames). springs: False (none),
#          floor: False (nothing kept above it), seam: seconds of a loop's end eased into its start.
#   ALWAYS [overlay(rig, t, length, state, move), ...] after every move's own overlay (a pet's life, a breath).
#   LIMIT (degrees, [bones]): those bones turn no faster a frame in any move, parents first (fingers that an IK'd hand
#          would flick round); a move's "limit" the same for it.
#   SPRINGS [(bone, stiffness, damping[, options])]: bones whose tail lags behind where the pose puts it and settles -
#          a mass on a stick: a belly, a jowl, an ear, a chain of links (parents before children). options a dict:
#          "hang": 0..1 of the target turned to hang straight down (a weight on a chain), "stretch": how far its length
#          may give (a belly that swells and sags: the bone scaled along its length), "turn": degrees a frame at most,
#          "length": its lever in tiles (or a function of the rig: lambda rig: 0.6 * rig.k) - glTF keeps no bone tails,
#          an imported leaf bone's length is a guess.
#          Natural frequency sqrt(stiffness)/2pi Hz: 300 bounces three times a second; damping 2 * 0.2 * sqrt(k) wobbles
#          a while, 2 * sqrt(k) not at all. An overlay may set rig.hang[bone] or rig.stiff[bone] for a frame.
#   GROUND [bones]: none of their points goes under the floor (the root raised; a move's "ground" its own list);
#          FLOOR_ROOT: the bone raised (else the first root bone).
#   FPS (24), SEAM_SECONDS (0.3).
# The rig an overlay works with: world space of the model as given (after prepare_model.py one unit is a tile, the
# floor at 0). rig.b(alias) the bone's name; rig.rest(b) / world(b) 4x4; rest_head, rest_tail, head, tail; length(b);
# place(b, M) the bone at a world matrix (children follow); turn(b, axis, degrees, about=None) about a world axis;
# rot(b, (x, y, z)) on top of its pose about the character's rest axes as poses are; rot_bone(b, (x, y, z)) about its
# own; shift(b, offset); aim(b, point_from, point_to, about=None); ik2(upper, lower, target, pole=None, end=None) turns
# two bones so lower's tail (or end's head) reaches target, the bend towards pole; lowest(b) its lowest skinned point;
# points(b) its own vertices at rest; floor_lift(bones); height (the model's top at rest), fps, frame, dt, move (its
# MOVES entry); rig.k (the model's height over moves.py's SOURCE_HEIGHT, 1 without it). For overlays, moves.py may import
# ease(u), bump(u, a, b, c, d), wave(t, period, phase) from tools/models/model_common.py and the legged gaits, chain
# waves and a breath from tools/models/rig_motion.py (this folder is on the path).
import bpy, sys, os, math, runpy
from mathutils import Matrix, Quaternion, Vector, Euler

argv = sys.argv[sys.argv.index("--") + 1:]
model_glb, config, out_glb = argv[:3]
sys.dont_write_bytecode = True                                          # no __pycache__ left in the mod's source
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))          # model_common, rig_motion
from model_common import blend, save_glb
opt = {argv[i][2:]: argv[i + 1] for i in range(3, len(argv) - 1, 2)}
only = set(opt["only"].split(",")) if "only" in opt else None
sys.path.insert(0, os.path.dirname(os.path.abspath(config)))            # the mod's own rig.py
cfg = runpy.run_path(config)
FPS = cfg.get("FPS", 24)
SEAM = cfg.get("SEAM_SECONDS", 0.3)
BONES = cfg.get("BONES", {})
POSES = cfg.get("POSES", {})
MOVES = cfg.get("MOVES", [])
ALWAYS = cfg.get("ALWAYS", [])
GROUND = cfg.get("GROUND", [])

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.render.fps = FPS
bpy.ops.import_scene.gltf(filepath=model_glb)
T = [o for o in bpy.context.scene.objects if o.type == 'ARMATURE'][0]
T.animation_data_create()
for tr in list(T.animation_data.nla_tracks): T.animation_data.nla_tracks.remove(tr)
T.animation_data.action = None
for pb in T.pose.bones: pb.rotation_mode = 'QUATERNION'; pb.matrix_basis = Matrix.Identity(4)
skin = [o for o in bpy.context.scene.objects if o.type == 'MESH' and o.vertex_groups]
Tw = T.matrix_world.copy(); Twi = Tw.inverted()
Tw_rot = Tw.to_quaternion()
Tw_scale = Tw.to_scale()[0]


def name(b): return BONES.get(b, b)


# Each bone's own vertices - those it moves most - and those furthest out every way, in its own space: its lowest
# point in any pose is among them.
dirs = [Vector((x, y, z)).normalized() for x in (-1, 0, 1) for y in (-1, 0, 1) for z in (-1, 0, 1) if (x, y, z) != (0, 0, 0)]
own_points, extremes, own_local = {}, {}, {}
for o in skin:
    names = {g.index: g.name for g in o.vertex_groups}
    for v in o.data.vertices:
        gs = [g for g in v.groups if names[g.group] in T.data.bones and g.weight > 0]
        if gs:
            g = max(gs, key=lambda g: g.weight)
            own_points.setdefault(names[g.group], []).append(Twi @ (o.matrix_world @ v.co))
for n, pts in own_points.items():
    inv = T.data.bones[n].matrix_local.inverted()
    local = [inv @ p for p in pts]
    extremes[n] = [max(local, key=lambda q: q.dot(d)) for d in dirs]
    own_local[n] = local                              # all of them: a body lying over is not caught by 26 directions
height = max((o.matrix_world @ v.co).z for o in skin for v in o.data.vertices)
roots = [b.name for b in T.data.bones if b.parent is None]
depth = {b.name: len(b.parent_recursive) for b in T.data.bones}
ROOT = name(cfg.get("FLOOR_ROOT", roots[0]))


class Rig:
    """What an overlay works with (see the head of this file)."""
    height = height
    fps = FPS
    dt = 1.0 / FPS
    k = height / cfg["SOURCE_HEIGHT"] if "SOURCE_HEIGHT" in cfg else 1.0
    frame = 0
    move = None
    hang, stiff = {}, {}
    def b(self, bone): return name(bone)
    def update(self): bpy.context.view_layer.update()
    def rest(self, bone): return Tw @ T.data.bones[name(bone)].matrix_local
    def rest_head(self, bone): return Tw @ T.data.bones[name(bone)].head_local
    def rest_tail(self, bone): return Tw @ T.data.bones[name(bone)].tail_local
    def length(self, bone): return T.data.bones[name(bone)].length * Tw_scale
    def world(self, bone): return Tw @ T.pose.bones[name(bone)].matrix
    def head(self, bone): return self.world(bone).to_translation()
    def tail(self, bone): return Tw @ T.pose.bones[name(bone)].tail
    def parent(self, bone):
        p = T.data.bones[name(bone)].parent; return p.name if p else None
    def points(self, bone): return [Tw @ p for p in own_points.get(name(bone), [])]
    def lowest(self, bone):
        n = name(bone)
        if n not in extremes: return self.head(n)
        m = self.world(n)
        pts = own_local.get(n) if len(own_local.get(n, ())) <= 1500 else extremes[n]
        return min((m @ q for q in pts), key=lambda p: p.z)
    def place(self, bone, world):
        T.pose.bones[name(bone)].matrix = Twi @ world; self.update()
    def turn(self, bone, axis, degrees, about=None):
        if abs(degrees) < 1e-7: return
        w = self.world(bone); p = Vector(about) if about is not None else w.to_translation()
        r = Matrix.Rotation(math.radians(degrees), 4, Vector(axis).normalized())
        self.place(bone, Matrix.Translation(p) @ r @ Matrix.Translation(-p) @ w)
    def rot(self, bone, xyz):
        pb = T.pose.bones[name(bone)]
        pb.matrix_basis = delta_basis(name(bone), xyz) @ pb.matrix_basis; self.update()
    def rot_bone(self, bone, xyz):
        pb = T.pose.bones[name(bone)]
        pb.matrix_basis = pb.matrix_basis @ Euler([math.radians(a) for a in xyz], 'XYZ').to_matrix().to_4x4(); self.update()
    def shift(self, bone, offset):
        self.place(bone, Matrix.Translation(Vector(offset)) @ self.world(bone))
    def aim(self, bone, point_from, point_to, about=None):
        p = Vector(about) if about is not None else self.head(bone)
        a, b = Vector(point_from) - p, Vector(point_to) - p
        if a.length < 1e-7 or b.length < 1e-7: return
        q = a.rotation_difference(b)
        self.place(bone, Matrix.Translation(p) @ q.to_matrix().to_4x4() @ Matrix.Translation(-p) @ self.world(bone))
    def ik2(self, upper, lower, target, pole=None, end=None):
        """upper and lower turned so lower's tail (or end's head) reaches target (as near as they reach), the bend
        towards pole (else the side it bends to now). Returns the point reached."""
        target = Vector(target)
        a, b = self.head(upper), self.head(lower)
        c = self.head(end) if end else self.tail(lower)
        l1, l2 = (b - a).length, (c - b).length
        d_vec = target - a; d = d_vec.length
        if d < 1e-7: return c
        d = min(max(d, abs(l1 - l2) + 1e-5), l1 + l2 - 1e-5)
        u = d_vec.normalized()
        side = (Vector(pole) - a) if pole is not None else (b - a)
        side = side - u * side.dot(u)
        if side.length < 1e-7:                                 # straight: bend it any way across
            side = u.orthogonal()
        side.normalize()
        x = (l1 * l1 - l2 * l2 + d * d) / (2 * d); y = math.sqrt(max(l1 * l1 - x * x, 0.0))
        knee = a + u * x + side * y
        self.aim(upper, b, knee, about=a)
        b2 = self.head(lower); c2 = self.head(end) if end else self.tail(lower)
        self.aim(lower, c2, a + u * d, about=b2)
        return self.head(end) if end else self.tail(lower)
    def floor_lift(self, bones, floor=0.0):
        under = min(self.lowest(b).z for b in bones)
        if under < floor: self.shift(ROOT, (0, 0, floor - under))
        return floor - under
    def basis(self, bone): return T.pose.bones[name(bone)].matrix_basis.copy()
    def set_basis(self, bone, m):
        T.pose.bones[name(bone)].matrix_basis = m; self.update()
rig = Rig()


# --- poses ------------------------------------------------------------------------------------------------------
rest_rot = {b.name: (Tw_rot @ b.matrix_local.to_quaternion()) for b in T.data.bones}   # world turn at rest
rest_rot_arm = {b.name: b.matrix_local.to_quaternion() for b in T.data.bones}


def delta_basis(bone, xyz):
    """A turn (x, y, z) degrees about the character's rest axes, as a bone's matrix_basis (its rest frame)."""
    q = Euler([math.radians(a) for a in xyz], 'XYZ').to_quaternion()
    qa = Tw_rot.inverted() @ q @ Tw_rot                         # in the armature's axes
    r0 = rest_rot_arm[bone]
    return (r0.inverted() @ qa @ r0).to_matrix().to_4x4()


def channels(spec, weight=1.0, out=None):
    """A pose (name, dict, or list of them / (name, weight)) as {bone: [rx, ry, rz, tx, ty, tz, log-scale]}."""
    out = {} if out is None else out
    if spec is None: return out
    if isinstance(spec, str): return channels(POSES[spec], weight, out)
    if isinstance(spec, tuple) and len(spec) == 2 and isinstance(spec[1], (int, float)) and not isinstance(spec[0], (int, float)):
        return channels(spec[0], weight * spec[1], out)
    if isinstance(spec, (list, tuple)):
        for s in spec: channels(s, weight, out)
        return out
    for b, v in spec.items():
        if b == "_from": channels(v, weight, out); continue
        n = name(b)
        if n not in T.pose.bones: raise KeyError("pose names a bone the model lacks: %s (%s)" % (b, n))
        c = out.setdefault(n, [0.0] * 7)
        if isinstance(v, dict):
            r, t, s = v.get("r", (0, 0, 0)), v.get("t", (0, 0, 0)), v.get("s", 1.0)
        else: r, t, s = v, (0, 0, 0), 1.0
        for i in range(3): c[i] += r[i] * weight; c[3 + i] += t[i] * weight
        c[6] += math.log(s) * weight
    return out


def apply(ch):
    """The model posed by channels (every other bone at rest)."""
    for pb in T.pose.bones: pb.matrix_basis = Matrix.Identity(4)
    for n, c in ch.items():
        r0 = rest_rot_arm[n]
        m = delta_basis(n, c[:3])
        if any(abs(x) > 1e-9 for x in c[3:6]):
            off = Tw.to_3x3().inverted() @ Vector(c[3:6])          # tiles to armature units
            loc = r0.inverted() @ off
            m = Matrix.Translation(loc) @ m
        if abs(c[6]) > 1e-9: m = m @ Matrix.Scale(math.exp(c[6]), 4)
        T.pose.bones[n].matrix_basis = m
    rig.update()


# Catmull-Rom over keys for every channel; per stretch an ease.
def key_value(keys, t, looped):
    """A channel's value at t (0..1) from keys [(t, value, ease)]: a loop's keys wrap round (its last stretch runs
    into its first key again), a move played once starts and ends at rest."""
    ks = list(keys)
    if len(ks) == 1: return ks[0][1]
    prev = nxt = None
    if looped:
        if ks[-1][0] < 1.0 - 1e-9: ks.append((ks[0][0] + 1.0, ks[0][1], ks[0][2]))
        prev = (ks[-2][0] - 1.0, ks[-2][1], ks[-2][2]); nxt = (ks[1][0] + 1.0, ks[1][1], ks[1][2])
        if t < ks[0][0]: t += 1.0
    if t <= ks[0][0]: return ks[0][1]
    if t >= ks[-1][0]: return ks[-1][1]
    i = max(j for j in range(len(ks) - 1) if ks[j][0] <= t)
    (t0, p0, mode), (t1, p1, mode1) = ks[i], ks[i + 1]
    h = max(t1 - t0, 1e-9); u = (t - t0) / h
    if mode == "hold": return p0
    if mode == "linear": return p0 + (p1 - p0) * u
    if mode in ("ease", "in", "out"):
        u = u * u * (3 - 2 * u) if mode == "ease" else (u * u if mode == "in" else 1 - (1 - u) * (1 - u))
        return p0 + (p1 - p0) * u
    a = ks[i - 1] if i > 0 else prev
    c = ks[i + 2] if i + 2 < len(ks) else nxt
    m0 = (p1 - a[1]) / max(t1 - a[0], 1e-9) * h if a is not None and a[2] != "hold" else 0.0
    m1 = (c[1] - p0) / max(c[0] - t0, 1e-9) * h if c is not None and mode1 != "hold" else 0.0
    return (2*u**3 - 3*u**2 + 1) * p0 + (u**3 - 2*u**2 + u) * m0 + (-2*u**3 + 3*u**2) * p1 + (u**3 - u**2) * m1


def keyed_channels(move, u, looped):
    base = move.get("base", "BASE")
    ch = channels(cfg.get("BASE") if base == "BASE" else base)
    keys = move.get("keys")
    if not keys: return ch
    parsed = [(k[0], channels(k[1]), k[2] if len(k) > 2 else "smooth") for k in keys]
    bones = set().union(*[set(p[1]) for p in parsed])
    for n in bones:
        out = ch.setdefault(n, [0.0] * 7)
        for c in range(7):
            ks = [(t, p.get(n, [0.0] * 7)[c], e) for t, p, e in parsed]
            if all(abs(x[1]) < 1e-12 for x in ks): continue
            out[c] += key_value(ks, u, looped)
    return ch


# --- springs: a mass at each bone's tail chasing where the pose puts it --------------------------------------------
class Spring:
    def __init__(self, bone, k, c, o=None):
        o = o if isinstance(o, dict) else ({"hang": 1.0} if o else {})
        self.bone, self.k, self.c = name(bone), k, c
        self.hang, self.stretch, self.turn = o.get("hang", 0.0), o.get("stretch", 0.0), o.get("turn")
        self.reach = o.get("length")                     # its lever in tiles (glTF keeps no tails: an imported bone's
                                                         # length is a guess; a belly's mass sits this far out)
        if callable(self.reach): self.reach = self.reach(rig)   # (a function of the rig: rig.k times the model's own)
        self.p = None; self.v = Vector((0, 0, 0)); self.prev = None

def run_springs(springs, dt, floor=True):
    for s in springs:
        w = rig.world(s.bone); head = w.to_translation()
        L = s.reach or rig.length(s.bone)
        tail = head + (rig.tail(s.bone) - head).normalized() * L
        share = rig.hang.get(s.bone, s.hang)
        target = tail
        if share > 0:
            hung = head + Vector((0, 0, -L))
            target = (tail - head).lerp(hung - head, min(share, 1.0)).normalized() * L + head
        if s.p is None: s.p = target.copy()
        k = s.k * rig.stiff.get(s.bone, 1.0); c = s.c * math.sqrt(rig.stiff.get(s.bone, 1.0))
        for _ in range(4):
            h = dt / 4
            s.v += ((target - s.p) * k - s.v * c) * h
            s.p += s.v * h
            d = s.p - head
            lo, hi = L * (1 - s.stretch), L * (1 + s.stretch)
            if d.length < 1e-9: d = target - head
            dl = min(max(d.length, lo), hi)
            fixed = head + d.normalized() * dl
            s.v -= (s.p - fixed) / h * 0.5 if (s.p - fixed).length > 1e-9 else Vector((0, 0, 0))
            s.p = fixed
        if floor and s.p.z < 0.004:                       # resting on the floor, not through it
            s.p.z = 0.004; s.v.z = max(s.v.z, 0.0)
        want = s.p - head; now = tail - head
        q = now.rotation_difference(want)
        if s.turn and s.prev is not None:                 # no faster than this a frame
            ang = math.degrees(s.prev.rotation_difference(q).angle)
            if ang > s.turn: q = s.prev.slerp(q, s.turn / ang)
        s.prev = q.copy()
        m = Matrix.Translation(head) @ q.to_matrix().to_4x4() @ Matrix.Translation(-head) @ w
        if s.stretch > 0:
            k_len = want.length / max(L, 1e-9)
            m = m @ Matrix.Diagonal((1.0 / math.sqrt(k_len), k_len, 1.0 / math.sqrt(k_len), 1.0))   # volume kept
        rig.place(s.bone, m)


def bake(mv, name_, poses_only=None):
    looped = not mv.get("once", False)
    seconds = mv.get("seconds", 1.0)
    frames = max(1, int(round(seconds * FPS))) if poses_only is None else 0
    springs = [Spring(*s) for s in cfg.get("SPRINGS", [])] if mv.get("springs", True) and poses_only is None else []
    seam = mv.get("seam", SEAM)
    baked, first = [], None
    rig.move = mv
    for lap in ((0, 1) if looped and springs else (1,)):
        state = {}
        for i in range(frames + 1):
            u = i / frames if frames else 0.0
            t = u * seconds
            rig.frame = i
            if poses_only is not None: apply(channels([cfg.get("BASE"), poses_only] if cfg.get("BASE") else poses_only))
            else: apply(keyed_channels(mv, u, looped))
            rig.hang.clear(); rig.stiff.clear()
            if "overlay" in mv: mv["overlay"](rig, t, seconds, state)
            for o in ALWAYS: o(rig, t, seconds, state, mv)
            limits = [(deg, b) for deg, names in [l for l in (cfg.get("LIMIT"), mv.get("limit")) if l] for b in names]
            limits.sort(key=lambda db: depth[name(db[1])])         # no faster than this a frame, parents first
            for deg, b in limits:
                q = rig.world(b).to_quaternion()
                p = state.setdefault("_limit", {}).get(name(b))
                if p is not None:
                    turn = math.degrees(p.rotation_difference(q).angle)
                    if turn > deg:
                        q = p.slerp(q, deg / turn); loc, _, sc = rig.world(b).decompose()
                        rig.place(b, Matrix.LocRotScale(loc, q, sc))
                state["_limit"][name(b)] = q
            ground = mv.get("ground", GROUND)
            if mv.get("floor", True) and ground:
                rig.floor_lift(ground)
            run_springs(springs, 1.0 / FPS, mv.get("floor", True))
            if lap == 0: continue
            if i == 0: first = {pb.name: pb.matrix_basis.copy() for pb in T.pose.bones}
            n = int(seam * FPS)
            if looped and n > 0 and i > frames - n:
                w = (i - (frames - n)) / n; w = w * w * (3 - 2 * w)
                for pb in T.pose.bones: pb.matrix_basis = blend(pb.matrix_basis, first[pb.name], w)
            baked.append({pb.name: pb.matrix_basis.copy() for pb in T.pose.bones})
    act = bpy.data.actions.new(name_)
    T.animation_data.action = act
    for i, pose in enumerate(baked):
        for pb in T.pose.bones:
            pb.matrix_basis = pose[pb.name]
            pb.keyframe_insert("rotation_quaternion", frame=i)
            pb.keyframe_insert("location", frame=i)
            pb.keyframe_insert("scale", frame=i)
    T.animation_data.action = None
    for pb in T.pose.bones: pb.matrix_basis = Matrix.Identity(4)
    print("MADE", name_, len(baked), "frames, %.2f s" % ((len(baked) - 1) / FPS))


for mv in MOVES:
    if only and mv["name"] not in only: continue
    bake(mv, mv["name"])
if opt.get("poses", "0") not in ("0", ""):
    for pname in POSES:
        if not pname.startswith("_"): bake({"once": True}, "pose:" + pname, poses_only=pname)

save_glb(out_glb, T)                                 # each action its own glTF animation
print("ACTIONS", [a.name for a in bpy.data.actions])
