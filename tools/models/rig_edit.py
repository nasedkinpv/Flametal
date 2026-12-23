# An automatic rig's skinning put right, and bones added for what should move on its own (a step of a skinned
# creature mod, after prepare_model.py; mods/modern-bile-demon/README.md shows it). An auto-rigger weights by
# nearness: horns and what hangs from them go with the forearms beside them in its T-pose, a chest with a jaw bone
# that sank into it, a belly with nothing that can make it jiggle. A per-mod `source/rig.py` says what to change:
#   Blender -b --factory-startup -P tools/models/rig_edit.py -- <in.glb> <rig.py> <out.glb>
# rig.py defines edit(r); r works in Blender's world space of the model as given (+x the character's left, -y its
# front, +z up, the floor at 0; after prepare_model.py one unit is a tile). A rig.py may also define SOURCE_HEIGHT
# (the height of the model it was written for: r.k is then this model's height over it, so positions written against
# the downloaded model's own numbers scale with whatever --height prepare_model.py was given).
#   r.k                       this model's height / SOURCE_HEIGHT (1 without it); r.v(x, y, z) a Vector times r.k
#   r.height, r.n             the model's top, its vertex count
#   r.pos[i]                  vertex i at rest (world); r.weights(i) {bone: weight}
#   r.head(b), r.tail(b)      a bone's rest head and tail (world)
#   r.add_bone(name, head, tail, parent, roll=0.0)   a new bone (world points), with an empty vertex group
#   r.select(fn)              the vertices where fn(p) is true (p: rest position; seam duplicates go together)
#   r.box(lo, hi), r.ellipsoid(centre, radii), r.side(point, normal) (the half-space the normal points into)
#   r.dominant(bones)         vertices whose largest weight is one of these bones; r.weighted(bones, at_least)
#   r.flood(seeds, allowed)   vertices reached from seeds over the mesh's edges (seam duplicates welded) inside
#                             `allowed` (a set) - a horn from its tip, cut off where it meets the head
#   r.nearest(point)          the vertex nearest a point
#   r.assign(verts, bone, w=1.0)            each takes w of its weight from bone (the rest scaled by 1 - w)
#   r.give(bone, fn, verts=None)            as assign, w = fn(p) per vertex (0..1: a soft region)
#   r.move(src_bones, bone, verts=None)     what src bones hold of these vertices goes to bone
#   r.smooth(bone, times=1, verts=None)     a bone's weights averaged with the neighbours' (a softer edge)
#   r.falloff(d, inner, outer)              1 inside inner, eased to 0 at outer
#   r.reshape(fn, verts=None)               the mesh itself changed: each vertex i moved by fn(p, i) (a world offset,
#                                           or None), seam duplicates alike - a belly made fatter; normals made anew
# Afterwards every vertex keeps its four largest weights, summing to 1 (the game reads four a vertex).
import bpy, sys, math, runpy, collections
from mathutils import Vector, Matrix

argv = sys.argv[sys.argv.index("--") + 1:]
src, config, out = argv[:3]
cfg = runpy.run_path(config)
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=src)
scn = bpy.context.scene
T = [o for o in scn.objects if o.type == 'ARMATURE'][0]
M = max((o for o in scn.objects if o.type == 'MESH' and o.vertex_groups), key=lambda o: len(o.data.vertices))
me = M.data


class Rig:
    def __init__(self):
        self.pos = [M.matrix_world @ v.co for v in me.vertices]
        self.n = len(self.pos)
        self.height = max(p.z for p in self.pos)
        self.k = self.height / cfg["SOURCE_HEIGHT"] if "SOURCE_HEIGHT" in cfg else 1.0
        key, self.rep = {}, []                 # seam duplicates (the same place, another UV) share one representative
        for i, p in enumerate(self.pos):
            self.rep.append(key.setdefault(tuple(round(c * 1e5) for c in p), i))
        self.dups = collections.defaultdict(list)
        for i, r in enumerate(self.rep): self.dups[r].append(i)
        self.nbr = collections.defaultdict(set)
        for e in me.edges:
            a, b = self.rep[e.vertices[0]], self.rep[e.vertices[1]]
            if a != b: self.nbr[a].add(b); self.nbr[b].add(a)
        names = {g.index: g.name for g in M.vertex_groups}
        self.w = [{names[g.group]: g.weight for g in v.groups if g.weight > 0} for v in me.vertices]
        self.added = []

    # --- where -------------------------------------------------------------------------------------------------
    def v(self, x, y, z): return Vector((x, y, z)) * self.k
    def head(self, b): return T.matrix_world @ T.data.bones[b].head_local
    def tail(self, b): return T.matrix_world @ T.data.bones[b].tail_local
    def weights(self, i): return dict(self.w[i])
    def select(self, fn): return {i for i, p in enumerate(self.pos) if fn(p)}
    def box(self, lo, hi):
        lo, hi = Vector(lo), Vector(hi)
        return self.select(lambda p: all(lo[k] <= p[k] <= hi[k] for k in range(3)))
    def ellipsoid(self, c, r):
        c, r = Vector(c), Vector(r)
        return self.select(lambda p: sum(((p[k] - c[k]) / r[k]) ** 2 for k in range(3)) <= 1.0)
    def side(self, point, normal):
        point, normal = Vector(point), Vector(normal)
        return self.select(lambda p: (p - point).dot(normal) >= 0)
    def dominant(self, bones):
        bones = set(bones)
        return {i for i, w in enumerate(self.w) if w and max(w, key=w.get) in bones}
    def weighted(self, bones, at_least=0.5):
        return {i for i, w in enumerate(self.w) if sum(w.get(b, 0) for b in bones) >= at_least}
    def nearest(self, point):
        point = Vector(point); return min(range(self.n), key=lambda i: (self.pos[i] - point).length)
    def flood(self, seeds, allowed):
        ok = {self.rep[i] for i in allowed}
        todo = [self.rep[i] for i in seeds if self.rep[i] in ok]; seen = set(todo)
        while todo:
            a = todo.pop()
            for b in self.nbr[a]:
                if b in ok and b not in seen: seen.add(b); todo.append(b)
        return {i for r in seen for i in self.dups[r]}
    @staticmethod
    def falloff(d, inner, outer):
        if d <= inner: return 1.0
        if d >= outer: return 0.0
        u = (outer - d) / (outer - inner); return u * u * (3 - 2 * u)

    # --- bones -------------------------------------------------------------------------------------------------
    def add_bone(self, name, head, tail, parent, roll=0.0):
        bpy.context.view_layer.objects.active = T; T.select_set(True)
        bpy.ops.object.mode_set(mode='EDIT')
        inv = T.matrix_world.inverted()
        eb = T.data.edit_bones.new(name)
        eb.head, eb.tail = inv @ Vector(head), inv @ Vector(tail)
        eb.roll = roll
        if parent: eb.parent = T.data.edit_bones[parent]
        bpy.ops.object.mode_set(mode='OBJECT')
        if name not in M.vertex_groups: M.vertex_groups.new(name=name)
        self.added.append(name)
        print("BONE", name, "under", parent, "from", tuple(round(c, 3) for c in head), "to", tuple(round(c, 3) for c in tail))

    # --- weights -----------------------------------------------------------------------------------------------
    def _take(self, i, bone, w):
        w = min(max(w, 0.0), 1.0)
        if w <= 0: return
        cur = self.w[i]
        for b in list(cur): cur[b] *= (1.0 - w)
        cur[bone] = cur.get(bone, 0.0) + w
    def assign(self, verts, bone, w=1.0):
        for i in verts: self._take(i, bone, w)
        print("ASSIGN", len(verts), "vertices to", bone, "at", w)
    def give(self, bone, fn, verts=None):
        n = 0
        for i in (range(self.n) if verts is None else verts):
            w = fn(self.pos[i])
            if w > 0: self._take(i, bone, w); n += 1
        print("GIVE", bone, n, "vertices")
    def move(self, src_bones, bone, verts=None):
        n = 0
        for i in (range(self.n) if verts is None else verts):
            cur = self.w[i]; got = sum(cur.pop(b, 0.0) for b in src_bones if b != bone)
            if got > 0: cur[bone] = cur.get(bone, 0.0) + got; n += 1
        print("MOVE", sorted(src_bones), "->", bone, n, "vertices")
    # --- shape (the geometry, not the weights) -----------------------------------------------------------------
    def reshape(self, fn, verts=None):
        n = 0
        for i in (range(self.n) if verts is None else verts):
            d = fn(self.pos[i], i)
            if d is None or Vector(d).length < 1e-9: continue
            self.pos[i] = self.pos[i] + Vector(d); n += 1
        self.reshaped = True
        print("RESHAPE", n, "vertices")
    def smooth(self, bone, times=1, verts=None):
        for _ in range(times):
            reps = {self.rep[i] for i in (range(self.n) if verts is None else verts)}
            new = {}
            for r in reps:
                ns = [r] + list(self.nbr[r])
                new[r] = sum(self.w[j].get(bone, 0.0) for j in ns) / len(ns)
            for r, target in new.items():
                for i in self.dups[r]:
                    cur = self.w[i]; old = cur.get(bone, 0.0)
                    rest = 1.0 - old
                    if rest > 1e-6:
                        for b in list(cur):
                            if b != bone: cur[b] *= (1.0 - target) / rest
                    cur[bone] = target
                    if target <= 0: cur.pop(bone, None)


r = Rig()
cfg["edit"](r)

if getattr(r, "reshaped", False):                # the moved vertices written back, their normals made anew
    inv = M.matrix_world.inverted()
    for v, p in zip(me.vertices, r.pos): v.co = inv @ p
    bpy.context.view_layer.objects.active = M; M.select_set(True)
    if me.has_custom_normals: bpy.ops.mesh.customdata_custom_splitnormals_clear()
    me.update()

# Four a vertex, summing to one; written back.
for g in list(M.vertex_groups): M.vertex_groups.remove(g)
groups = {}
for b in T.data.bones: groups[b.name] = M.vertex_groups.new(name=b.name)
for i, w in enumerate(r.w):
    top = sorted(((x, b) for b, x in w.items() if x > 1e-4 and b in groups), reverse=True)[:4]
    s = sum(x for x, _ in top)
    for x, b in top: groups[b].add([i], x / s, 'REPLACE')
moved = collections.Counter(b for w in r.w for b, x in w.items() if x > 0.05)
for b in r.added: print("MOVES", b, moved[b], "vertices")
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_animations=True, export_skins=True, export_morph=False,
                          export_image_format='AUTO', export_apply=False)
