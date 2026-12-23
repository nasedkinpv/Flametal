# What the model tools share (tools/models/*.py import it, each putting its own folder on sys.path first; a mod's
# source/moves.py may import it too, as retarget_ual.py and keyframe_rig.py put this folder on the path).
import math


# --- easing, for overlays ------------------------------------------------------------------------------------------
def ease(u): u = min(max(u, 0.0), 1.0); return u * u * (3 - 2 * u)
def bump(u, a, b, c, d): return ease((u - a) / max(b - a, 1e-9)) * (1 - ease((u - c) / max(d - c, 1e-9)))   # up a..b, held, down c..d
def wave(t, period, phase=0.0): return math.sin(2 * math.pi * (t / period + phase))


# --- Blender --------------------------------------------------------------------------------------------------------
# A Mixamo-named rig's bones (the Meshy models' and Mixamo's own: Left is the character's left, at +x), parents first.
MIXAMO = """Hips LeftUpLeg LeftLeg LeftFoot LeftToeBase RightUpLeg RightLeg RightFoot RightToeBase Spine Spine1 Spine2
LeftShoulder LeftArm LeftForeArm LeftHand LeftHandIndex1 LeftHandIndex2 LeftHandIndex3 LeftHandMiddle1 LeftHandMiddle2
LeftHandMiddle3 LeftHandPinky1 LeftHandPinky2 LeftHandPinky3 LeftHandRing1 LeftHandRing2 LeftHandRing3 LeftHandThumb1
LeftHandThumb2 LeftHandThumb3 Neck Head RightShoulder RightArm RightForeArm RightHand RightHandIndex1 RightHandIndex2
RightHandIndex3 RightHandMiddle1 RightHandMiddle2 RightHandMiddle3 RightHandPinky1 RightHandPinky2 RightHandPinky3
RightHandRing1 RightHandRing2 RightHandRing3 RightHandThumb1 RightHandThumb2 RightHandThumb3""".split()


def blend(a, b, w):
    """Two poses (matrix_basis) mixed: b's share w."""
    la, ra, sa = a.decompose(); lb, rb, sb = b.decompose()
    from mathutils import Matrix
    return Matrix.LocRotScale(la.lerp(lb, w), ra.slerp(rb, w), sa.lerp(sb, w))


def save_glb(path, armature=None):
    """The scene as one .glb, its pictures inside. With `armature`: each of its actions a glTF animation of its own
    (an NLA track each), as the game takes moves by name."""
    import bpy
    if armature is not None:
        armature.animation_data.action = None
        for a in bpy.data.actions:
            a.use_fake_user = True
            tr = armature.animation_data.nla_tracks.new(); tr.name = a.name; tr.strips.new(a.name, 0, a)
        bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', export_animations=True, export_animation_mode='NLA_TRACKS',
                                  export_skins=True, export_morph=False, export_image_format='AUTO')
    else:
        bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', export_animations=True, export_skins=True, export_morph=False,
                                  export_image_format='AUTO', export_apply=False)
