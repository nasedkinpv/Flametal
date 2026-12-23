# A look at a skinned model's moves before the game: each animation at a few points of its length, from above
# and in front as the game's camera sees a creature, and from its side (step 2: move_sheet_compose.py lays them
# out). A floor at 0 shows feet that sink or float; a model held below its origin (in_hand) needs --floor off.
#   Blender -b --factory-startup -P tools/models/move_sheet_render.py -- <model.glb> <out dir> [move,move,...]
#       [--columns 6] [--centre 0.45] [--floor on] [--size 200] [--zoom 1.25] [--views game,side]
# --size: pixels a picture; --zoom: the height in view (tiles); --views: which (game: above its front, as the game's
# camera sees it; side: its left; front: straight at it; back: from behind).
import bpy, sys, os, mathutils

argv = sys.argv[sys.argv.index("--") + 1:]
glb, out = argv[0], argv[1]
rest = argv[2:]
names = set(rest.pop(0).split(",")) if rest and not rest[0].startswith("--") and rest[0] else None
opt = {rest[i][2:]: rest[i + 1] for i in range(0, len(rest) - 1, 2)}
cols = int(opt.get("columns", "6"))
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb)
scn = bpy.context.scene
for o in scn.objects:
    if o.type == 'MESH' and not o.vertex_groups: o.hide_render = True   # the importer's bone shapes
arm = [o for o in scn.objects if o.type == 'ARMATURE'][0]
scn.render.engine = 'BLENDER_WORKBENCH'
scn.display.shading.light = 'STUDIO'; scn.display.shading.color_type = 'TEXTURE'
scn.view_settings.view_transform = 'Standard'; scn.view_settings.exposure = 1.3
scn.render.resolution_x = scn.render.resolution_y = int(opt.get("size", "200"))
cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam")); cam.data.type = 'ORTHO'; cam.data.ortho_scale = float(opt.get("zoom", "1.25"))
scn.collection.objects.link(cam); scn.camera = cam
if opt.get("floor", "on") == "on": bpy.ops.mesh.primitive_plane_add(size=3, location=(0, 0, 0))
centre = mathutils.Vector((0, 0, float(opt.get("centre", "0.45"))))
VIEWS = {"game": (0.35, -1, 1.2), "side": (1, 0, 0.12), "front": (0, -1, 0.12), "back": (0, 1, 0.12)}
views = [mathutils.Vector(VIEWS[v]) for v in opt.get("views", "game,side").split(",")]   # above its front (the game's), its left side
os.makedirs(out, exist_ok=True)
if arm.animation_data:
    for tr in arm.animation_data.nla_tracks: tr.mute = True
arm.animation_data_create()
done = []
for act in bpy.data.actions:
    if names and act.name not in names: continue
    arm.animation_data.action = act
    f0, f1 = act.frame_range
    for i in range(cols):
        f = f0 + (f1 - f0) * i / cols
        scn.frame_set(int(f), subframe=f - int(f))
        for j, d in enumerate(views):
            cam.location = centre + d.normalized() * 4
            cam.rotation_euler = (centre - cam.location).to_track_quat('-Z', 'Y').to_euler()
            scn.render.filepath = "%s/%s_%d_%d.png" % (out, act.name, j, i)
            bpy.ops.render.render(write_still=True)
    done.append(act.name)
print("RENDERED", done)
