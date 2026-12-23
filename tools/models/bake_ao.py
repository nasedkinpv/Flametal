# A model's ambient occlusion baked into a picture of its UVs (for model_maps.py --ao): how much of the open air each
# point of its surface sees, from its own shape in its bind pose - dark in the creases (under the arms, between the
# scales, the folds of a robe), white where it is open. The game takes it off the dungeon's even light (its fill and
# ambient), so a model reads as a shape where it has no shadows of its own. Nothing of the model is changed.
#   Blender -b --factory-startup -P tools/models/bake_ao.py -- MODEL.glb AO.png [--size 1024] [--samples 64]
#       [--distance 0.08] [--margin 8]
# --distance: how far a crease is looked into, in tiles (the model's units): about a hand's width at the scale of
# the game's creatures. --samples: Cycles' rays a texel. The picture is the UVs' as the model has them: several meshes
# on one material (a body and its whip) bake into the one picture.
# A picture works only where each point of the surface has a place of its own in it. A model whose UVs overlap or
# mirror (one half of it painted over the other: a downloaded model often is; tools/models/model_maps.py --check-uv
# says) takes its occlusion a vertex at a time instead:
#   Blender -b --factory-startup -P tools/models/bake_ao.py -- MODEL.glb AO.json --vertex 1 [--samples 64] [--distance 0.08]
# writes each vertex's place (the model's own glTF axes) and how open it is, for model_maps.py --vertex-ao.
import bpy, sys

argv = sys.argv[sys.argv.index("--") + 1:]
src, out = argv[0], argv[1]
opt = {argv[i][2:]: argv[i + 1] for i in range(2, len(argv) - 1, 2)}
size = int(opt.get("size", "1024"))
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=src)
scn = bpy.context.scene
for o in list(scn.objects):  # the importer's bone shapes (an icosphere about the origin, a tile across) are not the model
    if any(c.name.startswith("glTF_not_exported") for c in o.users_collection): bpy.data.objects.remove(o, do_unlink=True)

if opt.get("vertex", "0") not in ("0", ""):
    # A vertex at a time: rays over its side of the surface (cosine-weighted, a fixed spiral: the same each run), how many
    # get out within --distance, against the whole model in its bind pose (world space: the model's scale).
    import json, math, mathutils
    from mathutils.bvhtree import BVHTree
    for o in scn.objects:
        if o.type == 'ARMATURE':
            o.data.pose_position = 'REST'
            if o.animation_data: o.animation_data.action = None
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    meshes = [o for o in scn.objects if o.type == 'MESH']
    verts, polys = [], []
    for o in meshes:
        me = o.evaluated_get(dg).to_mesh()
        base = len(verts)
        verts += [o.matrix_world @ v.co for v in me.vertices]
        polys += [[base + i for i in p.vertices] for p in me.polygons]
        o.evaluated_get(dg).to_mesh_clear()
    tree = BVHTree.FromPolygons(verts, polys)
    reach, n = float(opt.get("distance", "0.08")), int(opt.get("samples", "64"))
    golden = math.pi * (3 - math.sqrt(5))
    dirs = [(math.cos(golden * k) * math.sqrt((k + 0.5) / n), math.sin(golden * k) * math.sqrt((k + 0.5) / n), math.sqrt(1 - (k + 0.5) / n))
            for k in range(n)]  # a cosine-weighted hemisphere, about +z
    rows = []
    for o in meshes:
        me = o.evaluated_get(dg).to_mesh()
        to_world = o.matrix_world
        normal_to_world = to_world.to_3x3().inverted().transposed()
        for v in me.vertices:
            p = to_world @ v.co
            nrm = (normal_to_world @ v.normal).normalized()
            t = nrm.orthogonal().normalized(); b = nrm.cross(t)
            open_ = 0
            for x, y, z in dirs:
                d = (t * x + b * y + nrm * z).normalized()
                hit = tree.ray_cast(p + nrm * 1e-4, d, reach)
                open_ += hit[0] is None
            # Its place in glTF's axes (y up: Blender's x, z, -y), in the bind pose: model_maps.py finds the file's vertex by it.
            rows.append([round(p.x, 5), round(p.z, 5), round(-p.y, 5), round(open_ / n, 4)])
        o.evaluated_get(dg).to_mesh_clear()
    json.dump({"axes": "glTF", "vertices": rows}, open(out, "w"))
    print("AO", out, len(rows), "vertices")
    sys.exit(0)
scn.render.engine = 'CYCLES'
scn.cycles.device = 'CPU'
scn.cycles.samples = int(opt.get("samples", "64"))
scn.world = scn.world or bpy.data.worlds.new("World")
scn.world.light_settings.distance = float(opt.get("distance", "0.08"))
scn.render.bake.margin = int(opt.get("margin", "8"))
scn.render.bake.use_clear = False                  # (cleared, the picture would be black outside its UVs)
for o in scn.objects:
    if o.type == 'ARMATURE':
        o.data.pose_position = 'REST'            # its bind pose, as the game's skin is given
        if o.animation_data: o.animation_data.action = None
image = bpy.data.images.new("ao", size, size, alpha=False)
image.generated_color = (1, 1, 1, 1)          # open where no UV lies: no dark seeps in from there as it is made smaller
meshes = [o for o in scn.objects if o.type == 'MESH']
for o in meshes:
    for slot in o.material_slots:
        m = slot.material
        if m is None or not m.use_nodes: continue
        node = m.node_tree.nodes.new('ShaderNodeTexImage')
        node.image = image
        m.node_tree.nodes.active = node           # the bake writes the active picture node
bpy.ops.object.select_all(action='DESELECT')
for o in meshes: o.select_set(True)
bpy.context.view_layer.objects.active = meshes[0]
bpy.ops.object.bake(type='AO', margin=scn.render.bake.margin)
image.filepath_raw = out
image.file_format = 'PNG'
image.save()
print("AO", out, size, "x", size)
