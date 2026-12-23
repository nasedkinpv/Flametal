# A mod creature's cards, step 1: its model rendered in Blender - a bust for the tall portrait and its head for
# the square icon, on transparent ground (step 2: creature_cards_compose.py frames them).
#   Blender -b --factory-startup -P tools/models/creature_cards_render.py -- <model.glb> <out dir>
#       [--action idle] [--frame 0] [--head BONE] [--portrait CENTRE,SIZE,YAW] [--icon CENTRE,SIZE,YAW]
#       [--icon-hide BONE,BONE] [--light 1.0] [--only portrait|icon]
# CENTRE and SIZE are parts of the model's height (0 its feet, 1 its top; SIZE the height in view), YAW the
# turn in degrees from its front (90: its left side, its profile). --head: the bone the views centre on across
# (else the middle of the model: a hunched one's head is not there). --icon-hide: bones whose parts the icon
# leaves out (what it holds: the head alone makes the sign). --light: the lamps' strength times this (a pale model
# wants less). The game's own portraits are busts - the head
# in the upper half, the chest at the foot, turned a little; its icons are the head alone, as a sign.
import bpy, sys, math, mathutils

argv = sys.argv[sys.argv.index("--") + 1:]
glb, out_dir = argv[0], argv[1]
opt = {argv[i][2:]: argv[i + 1] for i in range(2, len(argv) - 1, 2)}
three = lambda s: tuple(float(x) for x in s.split(","))
pc, ps, pyaw = three(opt.get("portrait", "0.76,0.52,25"))
ic, isz, iyaw = three(opt.get("icon", "0.84,0.34,0"))

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb)
scn = bpy.context.scene
arm = [o for o in scn.objects if o.type == 'ARMATURE']
if arm:                                             # posed as it stands: its idle's first frame
    a = arm[0]
    if a.animation_data:
        for tr in a.animation_data.nla_tracks: tr.mute = True
    acts = [x for x in bpy.data.actions if x.name.lower() == opt.get("action", "idle")]
    if acts: a.animation_data_create(); a.animation_data.action = acts[0]
scn.frame_set(int(opt.get("frame", "0")))
meshes = [o for o in scn.objects if o.type == 'MESH' and o.vertex_groups]
for o in scn.objects:
    if o.type == 'MESH' and o not in meshes: o.hide_render = True   # the importer's bone shapes
dg = bpy.context.evaluated_depsgraph_get()
lo = mathutils.Vector((1e9,) * 3); hi = -lo
for o in meshes:
    e = o.evaluated_get(dg); me = e.to_mesh()
    for v in me.vertices:
        w = e.matrix_world @ v.co; lo = mathutils.Vector(map(min, lo, w)); hi = mathutils.Vector(map(max, hi, w))
    e.to_mesh_clear()
H = hi.z - lo.z
centre = (lo + hi) / 2
scn.render.engine = 'BLENDER_EEVEE_NEXT' if 'BLENDER_EEVEE_NEXT' in [e.identifier for e in bpy.types.RenderSettings.bl_rna.properties['engine'].enum_items] else 'BLENDER_EEVEE'
scn.render.film_transparent = True
scn.view_settings.view_transform = 'Standard'       # the picture's own colours, not a film's
cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam")); cam.data.type = 'ORTHO'
scn.collection.objects.link(cam); scn.camera = cam

def light(name, energy, direction, colour, size):
    l = bpy.data.lights.new(name, 'AREA'); l.energy = energy; l.size = size; l.color = colour
    o = bpy.data.objects.new(name, l); scn.collection.objects.link(o)
    d = mathutils.Vector(direction).normalized()
    o.location = centre + d * 3
    o.rotation_euler = (-d).to_track_quat('-Z', 'Y').to_euler()
    return o
# a warm key from the front right and above, a cold rim from behind, a little fill: the game's portrait light
k = float(opt.get("light", "1.0"))
light("key", 220 * k, (-0.9, -1.6, 1.3), (1.0, 0.84, 0.66), 1.2)
light("rim", 260 * k, (1.2, 1.6, 0.8), (0.55, 0.65, 1.0), 1.0)
light("fill", 50 * k, (1.6, -1.0, 0.0), (0.8, 0.85, 1.0), 2.0)

across = centre
if arm and "head" in opt: across = arm[0].matrix_world @ arm[0].pose.bones[opt["head"]].head

def shoot(path, part, size, yaw, w, h):
    at = mathutils.Vector((across.x, across.y, lo.z + H * part))
    d = mathutils.Quaternion((0, 0, 1), math.radians(yaw)) @ mathutils.Vector((0, -1, 0))   # its front is -y
    cam.location = at + d * 4
    cam.rotation_euler = (at - cam.location).to_track_quat('-Z', 'Y').to_euler()
    cam.data.ortho_scale = H * size * max(w, h) / h
    scn.render.resolution_x, scn.render.resolution_y = w, h
    scn.render.filepath = path
    bpy.ops.render.render(write_still=True)

only = opt.get("only", "")                         # --only portrait | icon: the one picture (each from its own pose)
if only != "icon": shoot(out_dir + "/portrait_raw.png", pc, ps, pyaw, 512, 1024)
hide = [b for b in opt.get("icon-hide", "").split(",") if b]
if hide:
    a = arm[0]
    if a.animation_data: a.animation_data.action = None       # held as it is posed now
    for bone in hide: a.pose.bones[bone].scale = (0, 0, 0)  # its parts shrunk to nothing
    bpy.context.view_layer.update()
if only != "portrait": shoot(out_dir + "/icon_raw.png", ic, isz, iyaw, 512, 512)
print("BOUNDS", tuple(lo), tuple(hi))
