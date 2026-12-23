# A prop or a lock of hair made from nothing and skinned to the model (step 3 of a skinned creature mod;
# mods/modern-mistress/README.md): a tapered tube along a line of points - a whip's handle and lash, a ponytail, a
# tail, a rope - with a chain of bones along it, the first parented to a bone of the model, so the hand or the head
# carries it and retarget_ual.py's SPRINGS swing the rest. It is coloured from a patch of a picture the model already
# has (no new material), so the game still draws one picture per material.
#   Blender -b --factory-startup -P tools/models/add_chain.py -- <in.glb> <out.glb> --name whip --parent BONE
#       --points "x,y,z;x,y,z;..." --radius 0.008,0.002 [--bones 8] [--rigid 0.25] [--sides 8]
#       [--material body] [--uv u0,v0,u1,v1] [--thick 0.0,0.2,1.6]
# --points: where it runs as the model stands in its bind pose, in tiles (Blender's axes: +x the character's left, -y
#   its front, +z up; model_info.py of the prepared model shows where its bones are). Make what should hang hang
#   in the bind pose too (a lash from the fist down, a ponytail down the back): a "hang" spring hangs each bone by
#   its own lowest point.
# --radius: at its first point and its last, tapering between. --thick a,b,k: from a to b (parts of its length) the
#   radius is k times as much - a whip's handle.
# --bones: how many bones share its length after the rigid part; --rigid: the part of its length (from the first
#   point) that moves with the parent alone - a handle in a fist, the tie of a ponytail. Bones are <name>_1 .. _n.
#   --handle 1: that rigid part a bone of its own, <name>_0, under the parent - so a move can take it out of the hand
#   (a whip dropped as she dies).
# --uv: the rectangle of the material's picture (0..1, v from the top as in an image viewer) wrapped round it: u
#   round the tube, v along it - pick a patch of the colour it should have (dark leather, hair).
# --reskin 1 [--select 0.03] [--share 0.7]: no tube - the model's own loose parts (mesh islands) with that share of
#   their vertices within --select tiles of the line are given to the chain (a ponytail or a tail the rig left
#   skinned to the head and the back): its own hair swings.
# Repeat the whole set of options after another --name to add several in one go.
import bpy, sys, math, bmesh
from mathutils import Vector, Matrix

argv = sys.argv[sys.argv.index("--") + 1:]
src, out = argv[0], argv[1]
chains, cur = [], None
i = 2
while i < len(argv) - 1:
    k, v = argv[i][2:], argv[i + 1]
    if k == "name": cur = {"name": v}; chains.append(cur)
    else: cur[k] = v
    i += 2

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=src)
scn = bpy.context.scene
for o in list(scn.objects):                                     # the importer's bone shapes
    if o.type == 'MESH' and not o.vertex_groups and o.users_collection and any(pb.custom_shape == o for a in scn.objects if a.type == 'ARMATURE' for pb in a.pose.bones):
        bpy.data.objects.remove(o, do_unlink=True)
T = [o for o in scn.objects if o.type == 'ARMATURE'][0]
for pb in T.pose.bones: pb.custom_shape = None
Tw = T.matrix_world.copy(); Twi = Tw.inverted()
nums = lambda s: [float(x) for x in s.split(",")]

def resample(points, step):
    """The line through `points`, smoothed (Catmull-Rom) and cut every `step` tiles: [(point, part of its length)]."""
    P = [points[0]] + points + [points[-1]]
    dense = []
    for j in range(1, len(P) - 2):
        p0, p1, p2, p3 = P[j - 1], P[j], P[j + 1], P[j + 2]
        for s in range(16):
            t = s / 16
            dense.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t + (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t))
    dense.append(points[-1])
    lengths = [0.0]
    for a, b in zip(dense, dense[1:]): lengths.append(lengths[-1] + (b - a).length)
    total = lengths[-1]
    n = max(2, int(math.ceil(total / step)))
    outp, j = [], 0
    for s in range(n + 1):
        d = total * s / n
        while j < len(dense) - 2 and lengths[j + 1] < d: j += 1
        u = (d - lengths[j]) / max(lengths[j + 1] - lengths[j], 1e-9)
        outp.append((dense[j].lerp(dense[j + 1], min(max(u, 0), 1)), d / total))
    return outp, total

for c in chains:
    name, parent = c["name"], c["parent"]
    pts = [Vector(nums(p)) for p in c["points"].split(";")]
    r0, r1 = nums(c.get("radius", "0.008,0.002"))
    nb, rigid, sides = int(c.get("bones", "8")), float(c.get("rigid", "0")), int(c.get("sides", "8"))
    thick = nums(c["thick"]) if "thick" in c else None
    u0, v0, u1, v1 = nums(c.get("uv", "0,0,1,1"))
    rings, total = resample(pts, float(c.get("step", "0.008")))

    # The bones: from the end of the rigid part to the tip, nb of them, along the line.
    bpy.context.view_layer.objects.active = T
    bpy.ops.object.mode_set(mode='EDIT')
    eb = T.data.edit_bones
    def at(part):                                               # the point a part of its length along
        for (p, a), (q, b) in zip(rings, rings[1:]):
            if b >= part: return p.lerp(q, (part - a) / max(b - a, 1e-9))
        return rings[-1][0]
    marks = [rigid + (1 - rigid) * k / nb for k in range(nb + 1)]
    prev = eb[parent]
    names = []
    handle = None
    if c.get("handle", "0") not in ("0", "") and rigid > 0:   # the rigid part a bone of its own (<name>_0) under the
        h = eb.new("%s_0" % name)                              # parent: a whip that can leave the hand, a hat
        h.head, h.tail = Twi @ at(0.0), Twi @ at(rigid)
        h.parent = prev; prev = h; handle = h.name
    for k in range(nb):
        b = eb.new("%s_%d" % (name, k + 1))
        b.head, b.tail = Twi @ at(marks[k]), Twi @ at(marks[k + 1])
        b.parent = prev; b.use_connect = k > 0
        prev = b; names.append(b.name)
    bpy.ops.object.mode_set(mode='OBJECT')

    if c.get("reskin", "0") not in ("0", ""):
        # The model's own vertices given to the chain - a ponytail, a tail, a braid a rig left on the head and the
        # back: whole loose parts (mesh islands) of which `share` lie within `select` tiles of the line; each vertex
        # weighted by how far along the line it lies, as a tube's ring would be.
        R, share = float(c.get("select", "0.03")), float(c.get("share", "0.7"))
        def along(p):                                   # (part of the length, distance) of p's nearest point on the line
            best = (1e9, 0.0)
            for (a, ta), (b, tb) in zip(rings, rings[1:]):
                ab = b - a; u = max(0.0, min(1.0, (p - a).dot(ab) / max(ab.length_squared, 1e-12)))
                d = (a + ab * u - p).length
                if d < best[0]: best = (d, ta + (tb - ta) * u)
            return best[1], best[0]
        given = 0
        for ob in [o for o in scn.objects if o.type == 'MESH' and o.vertex_groups]:
            W = ob.matrix_world
            bm = bmesh.new(); bm.from_mesh(ob.data); bm.verts.ensure_lookup_table()
            seen = set(); take = []
            for v in bm.verts:                           # its loose parts
                if v.index in seen: continue
                stack, comp = [v], []; seen.add(v.index)
                while stack:
                    x = stack.pop(); comp.append(x.index)
                    for e in x.link_edges:
                        y = e.other_vert(x)
                        if y.index not in seen: seen.add(y.index); stack.append(y)
                pts = [(i, along(W @ bm.verts[i].co)) for i in comp]
                if sum(1 for _, (t, d) in pts if d <= R) >= share * len(pts): take += pts
            bm.free()
            groups = {n: (ob.vertex_groups.get(n) or ob.vertex_groups.new(name=n)) for n in [handle or parent] + names}
            mine = {g.index for g in groups.values()}
            for i, (part, d) in take:
                for g in list(ob.data.vertices[i].groups):  # its old weights go (the head, a shoulder, the spine)
                    if g.group not in mine: ob.vertex_groups[g.group].remove([i])
                for g in groups.values(): g.remove([i])
                if part <= rigid or nb == 0: groups[handle or parent].add([i], 1.0, 'REPLACE'); continue
                x = (part - rigid) / (1 - rigid) * nb
                k = min(int(x), nb - 1); f = x - k
                if f < 0.5 and k > 0: wa, a_, b_ = 0.5 + f, names[k], names[k - 1]
                elif f >= 0.5 and k < nb - 1: wa, a_, b_ = 1.5 - f, names[k], names[k + 1]
                else: wa, a_, b_ = 1.0, names[k], None
                groups[a_].add([i], wa, 'REPLACE')
                if b_: groups[b_].add([i], 1 - wa, 'REPLACE')
            given += len(take)
        print("CHAIN %s: %d of the model's own vertices given to bones %s on %s" % (name, given, ([handle] if handle else []) + names, parent))
        continue

    # The tube: a ring of `sides` every step, capped at both ends; each ring skinned to the bones about it.
    me = bpy.data.meshes.new(name); bm = bmesh.new()
    uvl = bm.loops.layers.uv.new("UVMap")
    ringv, frames = [], []
    up = Vector((0, 0, 1))
    for j, (p, part) in enumerate(rings):
        a = rings[min(j + 1, len(rings) - 1)][0] - rings[max(j - 1, 0)][0]
        t = a.normalized()
        side = (up if abs(t.dot(up)) < 0.9 else Vector((1, 0, 0))).cross(t).normalized()
        if frames:                                              # carried along (no twist from ring to ring)
            side = (frames[-1] - t * frames[-1].dot(t)).normalized()
        frames.append(side)
        other = t.cross(side)
        r = r0 + (r1 - r0) * part
        if thick and thick[0] <= part <= thick[1]: r *= thick[2]
        ringv.append([bm.verts.new(p + (side * math.cos(2 * math.pi * s / sides) + other * math.sin(2 * math.pi * s / sides)) * r) for s in range(sides)])
    bm.verts.ensure_lookup_table()
    for j in range(len(rings) - 1):
        for s in range(sides):
            f = bm.faces.new((ringv[j][s], ringv[j][(s + 1) % sides], ringv[j + 1][(s + 1) % sides], ringv[j + 1][s]))
            for l, (ss, jj) in zip(f.loops, ((s, j), (s + 1, j), (s + 1, j + 1), (s, j + 1))):
                l[uvl].uv = (u0 + (u1 - u0) * ss / sides, 1 - (v0 + (v1 - v0) * rings[jj][1]))
    for ring, flip in ((ringv[0], True), (ringv[-1], False)):  # caps
        f = bm.faces.new(list(reversed(ring)) if flip else ring)
        for l in f.loops: l[uvl].uv = ((u0 + u1) / 2, 1 - (v0 + v1) / 2)
    bm.verts.index_update(); ring_index = [[v.index for v in ring] for ring in ringv]
    bm.normal_update(); bm.to_mesh(me); bm.free()
    for poly in me.polygons: poly.use_smooth = True
    ob = bpy.data.objects.new(name, me); scn.collection.objects.link(ob)
    mat = bpy.data.materials.get(c.get("material", "body"))
    if mat: me.materials.append(mat)
    groups = {n: ob.vertex_groups.new(name=n) for n in [handle or parent] + names}
    for j, (p, part) in enumerate(rings):
        idx = ring_index[j]
        if part <= rigid or nb == 0: groups[handle or parent].add(idx, 1.0, 'REPLACE'); continue
        x = (part - rigid) / (1 - rigid) * nb                  # along the bones: 0 .. nb
        k = min(int(x), nb - 1); f = x - k
        # each ring between its bone and the next (the joint where they meet bends smoothly)
        if f < 0.5 and k > 0: wa, a_, b_ = 0.5 + f, names[k], names[k - 1]
        elif f >= 0.5 and k < nb - 1: wa, a_, b_ = 1.5 - f, names[k], names[k + 1]
        else: wa, a_, b_ = 1.0, names[k], None
        groups[a_].add(idx, wa, 'REPLACE')
        if b_: groups[b_].add(idx, 1 - wa, 'ADD')
    ob.parent = T; ob.matrix_parent_inverse = Twi
    mod = ob.modifiers.new("Armature", 'ARMATURE'); mod.object = T
    print("CHAIN %s: %d vertices, %.3f tiles, bones %s on %s" % (name, len(me.vertices), total, ([handle] if handle else []) + names, parent))

bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_animations=True, export_skins=True, export_morph=False,
                          export_image_format='AUTO', export_apply=False)
