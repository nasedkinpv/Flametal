# A rigid prop - a weapon, a lantern, a shield, made as a model of its own - put into a skinned model's hand: its mesh
# merged into the model with its own material and pictures (base colour, normal, roughness and metal), given to a bone
# of its own under the hand, so it rides through every move and a move may still turn it in the fist or let it fall
# (a step of a skinned creature mod; mods/modern-horned-reaper/README.md shows it). add_chain.py makes a prop from
# nothing (a whip, a ponytail); this one takes a designer's.
#   Blender -b --factory-startup -P tools/models/add_prop.py -- <model.glb> <prop.glb> <out.glb> --bone HAND --name NAME
#       --axis X,Y,Z --tip X,Y,Z --grip T --at X,Y,Z --to-axis X,Y,Z --to-tip X,Y,Z --length L [--roll DEG]
#       [--max-texture 1024] [--max-maps 512]
# The prop, in its own axes: --axis its direction through the fist, from the grip towards its head (a shaft's length);
# --tip the way its head points out from the shaft (a blade's, an axe head's); --grip the place it is held, as a part
# of its length along --axis (0 its foot, 1 its head): the shaft's centre there is what sits in the fist.
# The hand, in HAND's own rest axes and the model's armature units (as the downloaded model has them, before
# prepare_model.py scaled it): --at the middle of the fist (read it off a clip that holds something: the curled fingers'
# joints, between the first and the last), --to-axis the fist's tunnel (from the little finger's side to the index's),
# --to-tip where the head is to point (a hammer's face or an axe's edge: the way the knuckles point, along the hand
# bone, +y). --roll turns it further about its axis. --length: its length along --axis in the model's world units (tiles
# after prepare_model.py). The new bone NAME runs from the grip along the shaft; its own rest y is the shaft, z the tip.
# Its pictures no larger than --max-texture (base colour) and --max-maps (the rest): a prop is a few pixels on screen.
import bpy, sys, math
from mathutils import Matrix, Vector

argv = sys.argv[sys.argv.index("--") + 1:]
model, prop, out = argv[:3]
opt = {argv[i][2:]: argv[i + 1] for i in range(3, len(argv) - 1, 2)}
vec = lambda s: Vector(tuple(float(x) for x in s.split(",")))
bone, name = opt["bone"], opt["name"]
axis_p, tip_p, grip_t = vec(opt["axis"]).normalized(), vec(opt["tip"]), float(opt.get("grip", "0.25"))
at, to_axis, to_tip = vec(opt["at"]), vec(opt["to-axis"]).normalized(), vec(opt.get("to-tip", "0,1,0"))
length, roll = float(opt["length"]), float(opt.get("roll", "0"))

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=model)
scn = bpy.context.scene
T = [o for o in scn.objects if o.type == 'ARMATURE'][0]
body = max((o for o in scn.objects if o.type == 'MESH' and o.vertex_groups), key=lambda o: len(o.data.vertices))
seen = set(scn.objects)
bpy.ops.import_scene.gltf(filepath=prop)
parts = [o for o in scn.objects if o not in seen and o.type == 'MESH']
for o in [o for o in scn.objects if o not in seen and o.type != 'MESH']:
    for c in o.children: c.matrix_parent_inverse = Matrix.Identity(4)
bpy.context.view_layer.update()
for o in parts:                                       # its vertices in world space, no parents
    o.data.transform(o.matrix_world); mw = Matrix.Identity(4)
    o.parent = None; o.matrix_world = mw
for o in [o for o in scn.objects if o not in seen and o.type != 'MESH']: bpy.data.objects.remove(o, do_unlink=True)
if len(parts) > 1:
    bpy.ops.object.select_all(action='DESELECT')
    for o in parts: o.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]; bpy.ops.object.join()
P = parts[0]

# Where it is held: the shaft's centre at --grip of its length along --axis.
pts = [v.co.copy() for v in P.data.vertices]
along = [p.dot(axis_p) for p in pts]
lo, hi = min(along), max(along)
g = lo + grip_t * (hi - lo)
slab = [p for p, a in zip(pts, along) if abs(a - g) < 0.01 * (hi - lo)] or [min(pts, key=lambda p: abs(p.dot(axis_p) - g))]
grip_p = sum(slab, Vector()) / len(slab)
s = length / (hi - lo)

# The hand's rest frame in the world (the model's scale in it): the fist's middle, its tunnel and the tip's way.
Hw = T.matrix_world @ T.data.bones[bone].matrix_local
at_w = Hw @ at
a_w = (Hw.to_3x3() @ to_axis).normalized()
t_w = Hw.to_3x3() @ to_tip; t_w = (t_w - a_w * t_w.dot(a_w)).normalized()
t_p = (tip_p - axis_p * tip_p.dot(axis_p)).normalized()
src = Matrix((axis_p, t_p, axis_p.cross(t_p))).transposed()
dst = Matrix((a_w, t_w, a_w.cross(t_w))).transposed()
R = Matrix.Rotation(math.radians(roll), 3, a_w) @ dst @ src.inverted()
X = Matrix.Translation(at_w) @ R.to_4x4() @ Matrix.Scale(s, 4) @ Matrix.Translation(-grip_p)
P.data.transform(X)
head_w = at_w; tail_w = at_w + a_w * (hi - g) * s; tip_w = R @ t_p
print("PROP %s: %d vertices, %.3f long (x%.3f), held %.0f %% up its length, at %s" % (name, len(P.data.vertices), length, s, 100 * grip_t,
      tuple(round(c, 3) for c in head_w)))

# Its bone under the hand: from the grip along the shaft, its z the tip's way.
bpy.ops.object.select_all(action='DESELECT')
bpy.context.view_layer.objects.active = T; T.select_set(True)
bpy.ops.object.mode_set(mode='EDIT')
inv = T.matrix_world.inverted()
eb = T.data.edit_bones.new(name)
eb.head, eb.tail = inv @ head_w, inv @ tail_w
eb.align_roll((inv.to_3x3() @ tip_w).normalized())
eb.parent = T.data.edit_bones[bone]
bpy.ops.object.mode_set(mode='OBJECT')

# Its mesh given wholly to that bone and joined to the body (one skin; its own material and UVs on the body's first set).
vg = P.vertex_groups.new(name=name); vg.add(list(range(len(P.data.vertices))), 1.0, 'REPLACE')
uv_name = body.data.uv_layers.active.name if body.data.uv_layers.active else "UVMap"
for i, uv in enumerate(list(P.data.uv_layers)):
    if i == 0: uv.name = uv_name
    else: P.data.uv_layers.remove(uv)
for m in P.data.materials:
    if m and (not m.name or m.name.startswith("Material")): m.name = name
bpy.ops.object.select_all(action='DESELECT')
P.select_set(True); body.select_set(True); bpy.context.view_layer.objects.active = body
bpy.ops.object.join()
if name not in body.vertex_groups: body.vertex_groups.new(name=name)

# Its pictures no larger than a prop needs.
mt, mm = int(opt.get("max-texture", "1024")), int(opt.get("max-maps", "512"))
for m in [m for m in body.data.materials if m and m.name == name and m.use_nodes]:
    for n in m.node_tree.nodes:
        if n.type == 'TEX_IMAGE' and n.image:
            base = any(l.to_socket.name == "Base Color" for l in n.outputs[0].links)
            lim = mt if base else mm
            img = n.image
            if max(img.size) > lim:
                k = lim / max(img.size); img.scale(max(1, int(img.size[0] * k)), max(1, int(img.size[1] * k)))
            img.pack()
            print("PICTURE", img.name, tuple(img.size), "base colour" if base else "map")
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_animations=True, export_skins=True, export_morph=False,
                          export_image_format='AUTO', export_apply=False)
