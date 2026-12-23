# A skinned model's moves checked for what spoils them in the game: a bone that turns too far in one frame (a
# flip: a joint spinning round), a loop whose last frame is not its first (a pop at the seam), feet under the floor.
#   Blender -b --factory-startup -P tools/models/check_moves.py -- <model.glb> [--turn 45] [--seam 12] [--once die,cast,...]
#       [--touch "A,A|B,B" --touch-moves sleep,pray --touch-depth 0.004]   (INSIDE: A's vertices that deep in B's faces)
#       [--pace walk=573,run=1228 --feet FOOT,FOOT]   (SLIDE: a walk's planted foot off its pace, or drifting sideways)
#       [--round whip_,ponytail_]   (round things: their twist unseen, only their direction counts)
#       [--gait walk --posture HIPS,NECK,HEAD --feet FOOT,FOOT]   (HUNCH, NECK: bent beyond rest; LIMP: uneven steps)
# --turn: degrees a bone may turn between two frames (at the file's own rate); --seam: degrees its last frame may differ
# from its first; --once: moves played once (not loops: no seam). Prints the worst of each move, FLIP / SEAM lines.
import bpy, sys, math

argv = sys.argv[sys.argv.index("--") + 1:]
glb = argv[0]
opt = {argv[i][2:]: argv[i + 1] for i in range(1, len(argv) - 1, 2)}
turn, seam = float(opt.get("turn", "45")), float(opt.get("seam", "12"))
once = set(opt.get("once", "die,cast,fall_back,get_up,melee,happy").split(","))
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb)
arm = [o for o in bpy.context.scene.objects if o.type == 'ARMATURE'][0]
if arm.animation_data:
    for tr in arm.animation_data.nla_tracks: tr.mute = True
arm.animation_data_create()
skinned = [o for o in bpy.context.scene.objects if o.type == 'MESH' and o.vertex_groups]
used = set()                                        # the bones that move a vertex (an end bone that moves none cannot be seen)
for o in skinned:
    names = {g.index: g.name for g in o.vertex_groups}
    for v in o.data.vertices:
        used.update(names[g.group] for g in v.groups if g.weight > 0.01)
bones = [b.name for b in arm.data.bones if b.name in used]
# --touch "A,A|B,B": how deep the vertices moved by bones A (forearms, hands) go into the faces moved by bones B (her
# chest, her thighs) - crossed arms through her breast, hands through her knees; --touch-moves which moves to look at
# (every second frame of them).
touch = None
if "touch" in opt:
    A, Bs = (set(x.split(",")) for x in opt["touch"].split("|"))
    body = max(skinned, key=lambda o: len(o.data.vertices))
    names = {g.index: g.name for g in body.vertex_groups}
    dom = []
    for v in body.data.vertices:
        gs = sorted(((g.weight, names[g.group]) for g in v.groups), reverse=True)
        dom.append((gs[0][1] if gs else "", {n for w, n in gs if w > 0.05}))
    a_idx = [i for i, (d, ws) in enumerate(dom) if d in A and not (ws & Bs)]
    b_polys = [list(p.vertices) for p in body.data.polygons if all(dom[i][0] in Bs for i in p.vertices)]
    touch = (body, a_idx, b_polys, set(filter(None, opt.get("touch-moves", "").split(","))))
from mathutils.bvhtree import BVHTree
# --pace walk=573,run=1228 --feet FOOT,FOOT: a walk's planted foot should go back at dist/4096 tiles a second of the
# clip (the game plays a walk by the way gone): SLIDE when its median is more than 10% off, or it drifts sideways.
paces = {k: int(v) / 4096 for k, v in (x.split("=") for x in opt["pace"].split(","))} if "pace" in opt else {}
feet = opt.get("feet", "").split(",") if "feet" in opt else []
def inside(dg):
    body, a_idx, b_polys, _ = touch
    e = body.evaluated_get(dg); me = e.to_mesh()
    pts = [e.matrix_world @ v.co for v in me.vertices]; e.to_mesh_clear()
    tree = BVHTree.FromPolygons(pts, b_polys)
    deepest, who = 0.0, None
    for i in a_idx:
        hit = tree.find_nearest(pts[i], 0.04)
        if hit[0] is not None:
            d = -(pts[i] - hit[0]).dot(hit[1])
            if d > deepest: deepest, who = d, (i, hit[2])
    if who and opt.get("touch-why"):
        names = {g.index: g.name for g in body.vertex_groups}
        dom = lambda i: max(body.data.vertices[i].groups, key=lambda g: g.weight)
        print("WHY vertex %d of %s into a face of %s" % (who[0], names[dom(who[0]).group], sorted({names[dom(v).group] for v in b_polys[who[1]]})))
    return deepest
# --gait walk,run --posture HIPS,NECK,HEAD (with --feet): a walk's posture and rhythm. Per move: the spine's lean
# (hips to neck from upright), the neck's bend (neck to head from upright) and the head's pitch (its bone's own
# direction), each against the same measure in the model's rest pose - HUNCH (spine) or NECK (neck or head) when
# more than --bend degrees (12) beyond it at its worst; and each foot's steps from where it lands (a foot down after
# being up): the time from the left foot's landing to the right's and back, and how far ahead the landing foot is -
# LIMP when the two sides differ by more than --limp (10 %).
gait = set(filter(None, opt.get("gait", "").split(",")))
posture = opt.get("posture", "").split(",") if "posture" in opt else []
from mathutils import Vector as _V
def _lean(a, b):                                    # degrees from upright of a->b, forward (-y) positive
    d = b - a
    if d.length < 1e-9: return 0.0
    ang = math.degrees(math.acos(max(-1.0, min(1.0, d.normalized().z))))
    return ang if d.y <= 0 else -ang
rest_posture = None
if posture:
    H, N, Hd = (arm.matrix_world @ arm.data.bones[n].head_local for n in posture)
    head_dir = (arm.matrix_world.to_3x3() @ (arm.data.bones[posture[2]].tail_local - arm.data.bones[posture[2]].head_local))
    rest_posture = (_lean(H, N), _lean(N, Hd), _lean(_V((0, 0, 0)), head_dir))
bad = 0
# --round whip_,ponytail_: bones of round things (a lash, a lock of hair), whose turn about their own length cannot
# be seen: only their change of direction counts.
round_ = tuple(filter(None, opt.get("round", "").split(",")))
def angle(a, b, bone=""):                           # the shorter way round: q and -q are one turn
    if round_ and bone.startswith(round_):
        from mathutils import Vector
        return math.degrees((a @ Vector((0, 1, 0))).angle(b @ Vector((0, 1, 0))))
    d = math.degrees(a.rotation_difference(b).angle) % 360
    return min(d, 360 - d)
for act in bpy.data.actions:
    arm.animation_data.action = act
    f0, f1 = int(act.frame_range[0]), int(act.frame_range[1])
    rots, worst, low, low_bone = [], (0, "", 0), 9, ""
    deep = (0.0, 0)
    steps = []
    poses = []
    for f in range(f0, f1 + 1):
        bpy.context.scene.frame_set(f)
        r = {n: (arm.matrix_world @ arm.pose.bones[n].matrix).to_quaternion() for n in bones}
        if act.name in paces and feet: steps.append([arm.matrix_world @ arm.pose.bones[n].head for n in feet])
        if act.name in gait and posture:
            Hp, Np, Hdp = (arm.matrix_world @ arm.pose.bones[n].head for n in posture)
            hd = (arm.matrix_world @ arm.pose.bones[posture[2]].matrix).to_3x3() @ _V((0, 1, 0))
            ft = [arm.matrix_world @ arm.pose.bones[n].head for n in feet]
            poses.append((_lean(Hp, Np), _lean(Np, Hdp), _lean(_V((0, 0, 0)), hd), ft))
        if rots:
            for n in bones:
                a = angle(rots[-1][n], r[n], n)
                if a > worst[0]: worst = (a, n, f)
        rots.append(r)
        dg = bpy.context.evaluated_depsgraph_get()
        if touch and (not touch[3] or act.name in touch[3]) and (f - f0) % 2 == 0:
            d = inside(dg)
            if d > deep[0]: deep = (d, f)
        for o in skinned:
            e = o.evaluated_get(dg); me = e.to_mesh()
            z, i = min(((e.matrix_world @ v.co).z, i) for i, v in enumerate(me.vertices))
            if z < low:                             # and what it is: the bone that moves that point most, and when
                g = max(o.data.vertices[i].groups, key=lambda g: g.weight, default=None)
                low, low_bone = z, (o.vertex_groups[g.group].name if g else o.name) + ", frame %d" % f
            e.to_mesh_clear()
    s = max(((angle(rots[0][n], rots[-1][n], n), n) for n in bones), default=(0, ""))
    loop = act.name not in once
    print("MOVE %-12s %4d frames  most in a frame %5.1f deg (%s, frame %d)  seam %5.1f deg (%s)  lowest point %.3f (%s)" %
          (act.name, f1 - f0 + 1, worst[0], worst[1], worst[2], s[0], s[1], low, low_bone))
    if act.name in paces and feet:                  # a short walk's feet looked at between its frames too (as retarget does)
        steps = []
        for q in range(f0 * 4, f1 * 4 + 1):
            bpy.context.scene.frame_set(q // 4, subframe=(q % 4) / 4)
            steps.append([arm.matrix_world @ arm.pose.bones[n].head for n in feet])
    if steps:
        floor_z = min(min(p.z for p in fr) for fr in steps); fps = bpy.context.scene.render.fps
        back, side = [], []
        for i in range(1, len(steps) - 1):
            for k in range(len(feet)):
                if max(steps[j][k].z for j in (i - 1, i, i + 1)) <= floor_z + 0.01:
                    back.append((steps[i + 1][k].y - steps[i - 1][k].y) / 2 * fps * 4); side.append(abs(steps[i + 1][k].x - steps[i - 1][k].x) / 2 * fps * 4)
        if back:
            v = sorted(back)[len(back) // 2]; drift = sorted(side)[len(side) // 2]
            print("PACE %-12s planted foot back %.3f tiles/s of the clip (wanted %.3f: x%.2f), sideways %.3f" % (act.name, v, paces[act.name], v / paces[act.name], drift))
            if abs(v / paces[act.name] - 1) > 0.1 or drift > 0.15 * paces[act.name]: print("SLIDE", act.name); bad += 1
    if poses and rest_posture:
        names = ("spine", "neck", "head")
        out = []
        for k in range(3):
            vals = [p[k] - rest_posture[k] for p in poses]
            out.append("%s %+.1f..%+.1f (mean %+.1f)" % (names[k], min(vals), max(vals), sum(vals) / len(vals)))
            bent = max(abs(v) for v in vals)
            if bent > float(opt.get("bend", "12")): print(("HUNCH" if k == 0 else "NECK"), act.name, names[k], "%.1f deg" % bent); bad += 1
        print("POSTURE %-12s against rest, degrees forward: %s" % (act.name, ", ".join(out)))
        lows = [min(p[3][k].z for p in poses) for k in range(len(feet))]   # each foot against its own lowest
        down = [[p[3][k].z <= lows[k] + 0.006 for k in range(len(feet))] for p in poses]
        n = len(poses) - 1                           # a loop's last frame is its first: wrapped round once more
        lands = sorted((i, k) for k in range(len(feet)) for i in range(1, len(poses)) if down[i][k] and not down[i - 1][k])
        if act.name not in once and n > 0: lands = sorted(lands + [(i + n, k) for i, k in lands])
        if len(lands) >= 3:
            dur = {0: [], 1: []}; length = {0: [], 1: []}
            for (i0, k0), (i1, k1) in zip(lands, lands[1:]):
                if k0 != k1: dur[k1].append((i1 - i0) / bpy.context.scene.render.fps)
            for i, k in lands: length[k].append(poses[i % n if n else i][3][1 - k].y - poses[i % n if n else i][3][k].y)   # landing foot ahead (-y) of the other
            mean = lambda xs: sum(xs) / len(xs) if xs else 0.0
            dl, dr, ll, lr = mean(dur[0]), mean(dur[1]), mean(length[0]), mean(length[1])
            print("STEPS %-12s to the left foot %.3f s, to the right %.3f s; left step %.3f, right %.3f tiles (%d landings)" % (act.name, dl, dr, ll, lr, len(lands)))
            lim = float(opt.get("limp", "10")) / 100
            if (dl and dr and abs(dl - dr) / max(dl, dr) > lim) or (ll and lr and abs(ll - lr) / max(abs(ll), abs(lr)) > lim):
                print("LIMP", act.name); bad += 1
    if touch and (not touch[3] or act.name in touch[3]):
        print("TOUCH %-12s deepest %.4f tiles into the body (frame %d)" % (act.name, deep[0], deep[1]))
        if deep[0] > float(opt.get("touch-depth", "0.004")): print("INSIDE", act.name, "frame", deep[1]); bad += 1
    if worst[0] > turn: print("FLIP", act.name, worst[1], "frame", worst[2]); bad += 1
    if loop and s[0] > seam: print("SEAM", act.name, s[1]); bad += 1
print("CHECKED", len(bpy.data.actions), "moves,", bad, "problems")
