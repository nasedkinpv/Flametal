# What a downloaded character holds, before making it a creature (mods/MODELS.md, Part 2):
# its objects (which to take off), its bones with where they stand (which to map onto the animation
# library, which side is which), how many vertices each bone moves (what is skinned to what) and its
# animations.
#   Blender -b --factory-startup -P tools/models/model_info.py -- <scene.gltf|.glb|.fbx>
# Blender's axes: +x is the character's left when it faces -y (a glTF's front), +z up.
import bpy, sys, collections

p = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
if p.lower().endswith(".fbx"): bpy.ops.import_scene.fbx(filepath=p)
else: bpy.ops.import_scene.gltf(filepath=p)
scn = bpy.context.scene
shapes = {pb.custom_shape for o in scn.objects if o.type == 'ARMATURE' for pb in o.pose.bones if pb.custom_shape}
for o in scn.objects:
    if o.type == 'MESH' and o not in shapes:
        lo = [min((o.matrix_world @ v.co)[k] for v in o.data.vertices) for k in range(3)]
        hi = [max((o.matrix_world @ v.co)[k] for v in o.data.vertices) for k in range(3)]
        print("MESH %-28s %6d vertices  skinned %-5s  materials %s  from %s to %s" % (o.name, len(o.data.vertices), bool(o.vertex_groups),
              [m.name for m in o.data.materials], tuple(round(x, 2) for x in lo), tuple(round(x, 2) for x in hi)))
for o in scn.objects:
    if o.type != 'ARMATURE': continue
    moved = collections.Counter()
    for m in scn.objects:
        if m.type == 'MESH' and m.find_armature() == o:
            names = {g.index: g.name for g in m.vertex_groups}
            for v in m.data.vertices:
                for g in v.groups:
                    if g.weight > 0.05: moved[names[g.group]] += 1
    for b in o.data.bones:
        h = o.matrix_world @ b.head_local
        print("BONE %-28s parent %-28s at %s  moves %d vertices" % (b.name, b.parent.name if b.parent else "-", tuple(round(x, 3) for x in h), moved[b.name]))
fps = scn.render.fps
for a in bpy.data.actions:
    f0, f1 = a.frame_range
    print("ANIMATION %-28s %.2f s" % (a.name, (f1 - f0) / fps))
