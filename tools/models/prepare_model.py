# A downloaded character made ready for the game (the prepare stage of a skinned creature mod; mods/MODELS.md):
# its stray parts taken off, its emission dropped, its surface maps kept (normal, roughness and metallic, occlusion:
# the game lights a model by them, mods/MODELS.md, Part 1), its own animation named,
# stood on the floor and centred, scaled to a height in tiles, and - for a long robe skinned to the hips alone -
# the robe's lower half given to the thighs too, so the legs move it instead of stepping through it.
#   Blender -b --factory-startup -P tools/models/prepare_model.py -- <scene.gltf|.glb|.fbx> <out.glb>
#       [--remove Object_8,...] [--action idle | --drop-actions 1] [--height 0.95]
#       [--robe HIPS,THIGH_ON_PLUS_X,THIGH_ON_MINUS_X,TOP,BOTTOM,STRENGTH] [--brighten 1.3] [--gamma 1.3] [--max-texture 2048]
#       [--max-maps 1024] [--base-only 1]
# --action names the clip a model came with when it has one (several keep their own names).
# --drop-actions 1: the animations it came with are not kept (one you may not ship - a Mixamo clip may not be
# given away - or none worth keeping); it is measured and exported in its bind pose, and retarget_ual.py then makes
# every move, `idle` too.
# --robe: vertices weighted mostly to HIPS between heights TOP and BOTTOM (parts of the model's height, 0 the
# floor) take up to STRENGTH of their weight from the thigh on their side - none at TOP, all of it at BOTTOM; those
# near the middle share it between both thighs. --brighten: its pictures' colours times this (a model made for a
# bright viewer reads too dark among the game's creatures under the dungeon's light); --gamma: its darks lifted more
# than its lights (colour to the power 1/gamma: black leather beside pale skin, which a plain --brighten burns out) -
# both on the base colour alone; the game shapes a model with its own light now, so lift little (the Valkyrie: 1.15).
# --max-texture: the base colour no larger than this; --max-maps: the surface maps (default 1024). --base-only 1: the
# surface maps dropped too, as this did before 2026-11-30 (the model then lit by its own normals alone).
# Blender's axes: +x is the character's left, -y its front, +z up.
import bpy, sys, mathutils

argv = sys.argv[sys.argv.index("--") + 1:]
src, out = argv[0], argv[1]
opt = {argv[i][2:]: argv[i + 1] for i in range(2, len(argv) - 1, 2)}
bpy.ops.wm.read_factory_settings(use_empty=True)
if src.lower().endswith(".fbx"): bpy.ops.import_scene.fbx(filepath=src)
else: bpy.ops.import_scene.gltf(filepath=src)
scn = bpy.context.scene

for name in filter(None, opt.get("remove", "").split(",")):    # its parts the game should not draw (a base, a prop)
    o = scn.objects.get(name)
    if o: bpy.data.objects.remove(o, do_unlink=True)
for o in [o for o in scn.objects if o.type == 'ARMATURE']:      # the importer's bone shapes are not the model's
    shapes = {pb.custom_shape for pb in o.pose.bones if pb.custom_shape}
    for pb in o.pose.bones: pb.custom_shape = None
    for shape in shapes: bpy.data.objects.remove(shape, do_unlink=True)
if opt.get("drop-actions", "0") not in ("0", ""):              # its own clips go: none of them is shipped
    for o in scn.objects:
        if o.animation_data:
            for tr in list(o.animation_data.nla_tracks): o.animation_data.nla_tracks.remove(tr)
            o.animation_data.action = None
    for a in list(bpy.data.actions): bpy.data.actions.remove(a)
    for o in scn.objects:
        if o.type == 'ARMATURE':
            for pb in o.pose.bones: pb.matrix_basis = mathutils.Matrix.Identity(4)
if "action" in opt and len(bpy.data.actions) == 1:              # the one clip it came with, named as the game's move
    bpy.data.actions[0].name = opt["action"]                    # (several keep their names: retarget_ual.py picks them)
base_only = opt.get("base-only", "0") not in ("0", "")
base_images = set()                                             # the base colour's pictures: what --brighten, --gamma touch
for m in bpy.data.materials:                                    # no emission (the game does not read it)
    if m.use_nodes:
        for n in m.node_tree.nodes:
            if n.type == 'BSDF_PRINCIPLED':
                for s in ("Emission Color", "Emission"):
                    if s in n.inputs:
                        for l in list(n.inputs[s].links): m.node_tree.links.remove(l)
                if "Emission Strength" in n.inputs: n.inputs["Emission Strength"].default_value = 0.0
                for l in n.inputs["Base Color"].links:
                    if l.from_node.type == 'TEX_IMAGE' and l.from_node.image: base_images.add(l.from_node.image)
                if base_only:                                   # (--base-only: its other pictures not exported either;
                    for s in n.inputs:                          # its alpha is: the game cuts a MASK out, blends a BLEND)
                        if s.name not in ("Base Color", "Alpha"):
                            for l in list(s.links): m.node_tree.links.remove(l)
        if base_only:
            for g in [n for n in m.node_tree.nodes if n.type == 'GROUP']:  # the importer's occlusion holder
                for s in g.inputs:
                    for l in list(s.links): m.node_tree.links.remove(l)
        for _ in range(3):                                      # what fed them, and what fed those
            used = {l.from_node for l in m.node_tree.links}
            for n in [n for n in m.node_tree.nodes if n.type in ('TEX_IMAGE', 'NORMAL_MAP', 'MIX', 'SEPARATE_COLOR', 'MATH') and n not in used]:
                m.node_tree.nodes.remove(n)

for img in {n.image for mt in bpy.data.materials if mt.use_nodes for n in mt.node_tree.nodes if n.type == 'TEX_IMAGE' and n.image}:
    # its pictures no larger than these (a 4096 base colour is 16 MB; a creature on screen is a few hundred pixels)
    m = int(opt.get("max-texture", "0")) if img in base_images else int(opt.get("max-maps", "1024"))
    if m and max(img.size) > m:
        k = m / max(img.size); img.scale(max(1, int(img.size[0] * k)), max(1, int(img.size[1] * k))); img.pack()
        print("SCALED", img.name, tuple(img.size))
if "brighten" in opt or "gamma" in opt:
    import numpy as np
    k, g = float(opt.get("brighten", "1")), float(opt.get("gamma", "1"))
    for img in base_images:                                     # the base colour alone: never a normal or surface map
        px = np.empty(len(img.pixels), dtype=np.float32); img.pixels.foreach_get(px)
        px = px.reshape(-1, 4); px[:, :3] = np.clip(np.power(np.clip(px[:, :3], 0, 1), 1.0 / g) * k, 0, 1)
        img.pixels.foreach_set(px.ravel()); img.update()
        img.pack()                                      # the changed picture is what is exported
        print("BRIGHTENED", img.name, "x%g, gamma %g" % (k, g))
meshes = [o for o in scn.objects if o.type == 'MESH']
scn.frame_set(0)
dg = bpy.context.evaluated_depsgraph_get()
lo = mathutils.Vector((1e9,) * 3); hi = -lo
for o in meshes:
    e = o.evaluated_get(dg); me = e.to_mesh()
    for v in me.vertices:
        w = e.matrix_world @ v.co; lo = mathutils.Vector(map(min, lo, w)); hi = mathutils.Vector(map(max, hi, w))
    e.to_mesh_clear()

if "robe" in opt:
    hips, plus, minus, top, bottom, strength = opt["robe"].split(",")
    top, bottom, strength = float(top), float(bottom), float(strength)
    H = hi.z - lo.z
    for o in meshes:
        groups = {g.name: g for g in o.vertex_groups}
        if hips not in groups: continue
        for name in (plus, minus):
            if name not in groups: groups[name] = o.vertex_groups.new(name=name)
        gi = {g.index: g.name for g in o.vertex_groups}
        moved = 0
        for v in o.data.vertices:
            weights = {gi[g.group]: g.weight for g in v.groups}
            if weights.get(hips, 0) < 0.5: continue                      # the legs and the rest keep their own
            p = o.matrix_world @ v.co
            h = (p.z - lo.z) / H
            if h >= top or h <= 0: continue
            t = min(1.0, (top - h) / max(top - bottom, 1e-6))
            t = t * t * (3 - 2 * t) * strength                           # eased: none at the top, the most at the bottom
            side = min(1.0, max(0.0, 0.5 + (p.x - (lo.x + hi.x) / 2) / (0.12 * H)))   # 1: on +x, 0: on -x, between near the middle
            take = weights[hips] * t
            groups[hips].add([v.index], weights[hips] - take, 'REPLACE')
            groups[plus].add([v.index], weights.get(plus, 0) + take * side, 'REPLACE')
            groups[minus].add([v.index], weights.get(minus, 0) + take * (1 - side), 'REPLACE')
            moved += 1
        print("ROBE", o.name, moved, "vertices given to the thighs")

k = float(opt.get("height", "0.95")) / (hi.z - lo.z)                # one unit a tile
roots = [o for o in scn.objects if o.parent is None]
pivot = bpy.data.objects.new("Model", None); scn.collection.objects.link(pivot)
for o in roots: o.parent = pivot
pivot.scale = (k, k, k)
pivot.location = (-(lo.x + hi.x) / 2 * k, -(lo.y + hi.y) / 2 * k, -lo.z * k)   # centred, its feet on the floor
print("HEIGHT", hi.z - lo.z, "SCALE", k)
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_animations=True, export_skins=True, export_morph=False,
                          export_image_format='AUTO', export_apply=False)
