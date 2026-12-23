# Procedural motion for keyframe_rig.py's overlays, for any rig: legs that walk with their feet planted, chains that
# wave (a tail, a neck, a wing's fingers), a breath, a head that looks at a point. Pure pose math on the `rig` an
# overlay is given (keyframe_rig.py's head says what it holds); nothing here keys or exports.
#   import rig_motion as rm
#   def overlay(rig, t, length, state):
#       ph = rm.gait(rig, t, LEGS, cycle=0.6, stride=0.2, lift=0.05, body="hips", bob=0.01)
#       rm.chain_wave(rig, t, ["tail1", "tail2", "tail3"], degrees=6, period=0.6)
# Space: the model's world (+x its left, -y its front, +z up, the floor at 0; one unit a tile after prepare_model.py).
import math
from mathutils import Matrix, Vector
from model_common import ease, wave


def phase_of(t, cycle, phase=0.0):
    """Where in its cycle (0..1) a leg is at t seconds."""
    return (t / cycle + phase) % 1.0


def foot_path(p, duty, stride, lift):
    """A foot's (dy, dz, swing) at phase p of its cycle: down for `duty` of it, going back from stride/2 in front of
    its place to stride/2 behind at a steady pace (stride / (duty x cycle) tiles a second: the pace the game plays a
    walk at, its ArtResource dist / 4096), then lifted and carried forward again (swing 0..1, else -1)."""
    if p < duty:
        return -stride / 2 + stride * (p / duty), 0.0, -1.0
    u = (p - duty) / (1 - duty)
    # forward fastest mid-swing, the lift highest a little before it (the toe clears the floor, then reaches out)
    return stride / 2 - stride * ease(u), lift * math.sin(math.pi * u) ** 0.8 * (1.15 - 0.3 * u), u


def pace(stride, duty, cycle):
    """Tiles a second a planted foot goes back: compare with the base creature's walk dist / 4096."""
    return stride / (duty * cycle)


def cycle_for(stride, duty, dist):
    """The cycle (seconds) at which a planted foot keeps to the floor for a walk ArtResource dist (4096 a tile)."""
    return stride / (duty * dist / 4096.0)


def _rot_only(m):
    """A world matrix without its place (its turn and the model's scale)."""
    return m.to_3x3().to_4x4()


def gait(rig, t, legs, cycle, stride, lift, duty=0.65, body=None, bob=0.0, bob_per_cycle=2, bob_phase=0.0,
         sway=0.0, sway_phase=0.0, roll=0.0, pitch=0.0, pitch_phase=0.0, yaw=0.0):
    """Legs walking on the spot as the game moves the creature: each leg a dict
        upper, lower       the two bones bent to reach the foot (thigh and shin, upper arm and forearm)
        end                the bone whose head is the foot's place (an ankle under a digitigrade shin, a wrist);
                           default: lower's tail
        phase              0..1, its place in the cycle (a four-legged walk: hind 0, fore 0.25, other hind 0.5, other
                           fore 0.75)
        flat               bones kept turned as they stand at rest (the foot down flat on the floor), parents first:
                           default [end]; with flat_pose=True as they stand in the pose instead
        curl               degrees the first of them tips about x as it swings (toes trailing, then reaching)
        pole               a world offset from the hip the knee bends towards (default: as it bends now)
        stride, lift       this leg's own, if not the gait's
        home               where its foot stands (a world point; default: where the pose puts it)
    The body (a bone, usually the hips' root) bobs `bob` tiles `bob_per_cycle` times a cycle, sways `sway` tiles
    side to side once a cycle, rolls `roll` and pitches `pitch` degrees, yaws `yaw`. Where each foot stands is taken
    from the pose before the body moves, so the feet keep to the floor. Returns {leg index: (phase, swing)}."""
    homes = []
    for leg in legs:
        end = leg.get("end")
        foot = Vector(leg["home"]) if "home" in leg else rig.head(end) if end else rig.tail(leg["lower"])
        flat = leg.get("flat", [end] if end else [])
        homes.append((foot.copy(), [(b, _rot_only(rig.world(b) if leg.get("flat_pose") else rig.rest(b))) for b in flat]))
    if body:
        u = t / cycle
        z = bob * math.cos(2 * math.pi * (u * bob_per_cycle + bob_phase))
        x = sway * math.sin(2 * math.pi * (u + sway_phase))
        rig.shift(body, (x, 0.0, z))
        h = rig.head(body)
        if roll: rig.turn(body, (0, 1, 0), roll * math.sin(2 * math.pi * (u + sway_phase)), about=h)
        if pitch: rig.turn(body, (1, 0, 0), pitch * math.cos(2 * math.pi * (u * bob_per_cycle + pitch_phase)), about=h)
        if yaw: rig.turn(body, (0, 0, 1), yaw * math.sin(2 * math.pi * (u + sway_phase)), about=h)
    out = {}
    for i, leg in enumerate(legs):
        foot, flat = homes[i]
        p = phase_of(t, cycle, leg.get("phase", 0.0))
        dy, dz, swing = foot_path(p, leg.get("duty", duty), leg.get("stride", stride), leg.get("lift", lift))
        target = foot + Vector((0.0, dy, dz))
        pole = rig.head(leg["upper"]) + Vector(leg["pole"]) if "pole" in leg else None
        rig.ik2(leg["upper"], leg["lower"], target, pole=pole, end=leg.get("end"))
        for j, (b, r) in enumerate(flat):
            m = Matrix.Translation(rig.head(b)) @ r
            if j == 0 and swing >= 0 and leg.get("curl"):
                m = Matrix.Translation(rig.head(b)) @ Matrix.Rotation(math.radians(leg["curl"] * math.sin(math.pi * swing)), 4, 'X') @ r
            rig.place(b, m)
        out[i] = (p, swing)
    return out


def plant(rig, leg, target, flat=True, turn=None):
    """One leg's foot to a world point (a paw raised to strike, set on a step), the foot kept turned as it stands at
    rest (flat_pose: as in the pose; flat=False: as the leg's bend leaves it), turned on top by `turn` degrees about
    the character's x (a paw tipped up to rake) if given."""
    end = leg.get("end")
    keep = [(b, _rot_only(rig.world(b) if leg.get("flat_pose") else rig.rest(b))) for b in leg.get("flat", [end] if end else [])] if flat else []
    if turn and keep: keep[0] = (keep[0][0], Matrix.Rotation(math.radians(turn), 4, 'X') @ keep[0][1])
    pole = rig.head(leg["upper"]) + Vector(leg["pole"]) if "pole" in leg else None
    rig.ik2(leg["upper"], leg["lower"], Vector(target), pole=pole, end=end)
    for b, r in keep: rig.place(b, Matrix.Translation(rig.head(b)) @ r)


def foot_point(rig, leg):
    """Where a leg's foot is now (its end's head, or lower's tail)."""
    return rig.head(leg["end"]) if leg.get("end") else rig.tail(leg["lower"])


def chain_wave(rig, t, bones, degrees, period, lag=0.12, axis="z", phase=0.0, grow=1.0):
    """A wave running down a chain (parents first): each bone turned `degrees` x grow^i about the character's axis
    (z: side to side, x: up and down, y: a twist), a little later than its parent (lag: part of a period) - a tail's
    sway, a neck's weave, a wing's fingers rippling."""
    k = {"x": 0, "y": 1, "z": 2}[axis]
    for i, b in enumerate(bones):
        a = degrees * (grow ** i) * wave(t, period, phase - i * lag)
        v = [0.0, 0.0, 0.0]; v[k] = a
        rig.rot(b, tuple(v))


def chain_bend(rig, bones, degrees, axis="z", grow=1.0):
    """A chain curled evenly (a tail laid round, a neck arched): each bone turned degrees x grow^i."""
    k = {"x": 0, "y": 1, "z": 2}[axis]
    for i, b in enumerate(bones):
        v = [0.0, 0.0, 0.0]; v[k] = degrees * (grow ** i)
        rig.rot(b, tuple(v))


def breathe(rig, t, period, bones, phase=0.0):
    """A breath: {bone: degrees about x} each turned by that much at the top of the breath (the chest up, the neck
    and head turned back down by as much so the face keeps still); in through 40% of the period, out through 60%."""
    u = (t / period + phase) % 1.0
    s = ease(u / 0.4) if u < 0.4 else 1 - ease((u - 0.4) / 0.6)
    for b, d in bones.items():
        rig.rot(b, (d * s, 0.0, 0.0))
    return s


def look_at(rig, bones, point, share=None, forward=(0, -1, 0), limit=60.0):
    """A neck and head turned so the last bone faces a world point, shared among the chain (share: each one's part,
    default even). `forward`: the head's front at rest (a glTF character faces -y). Each bone turns at most `limit`."""
    share = share or [1.0 / len(bones)] * len(bones)
    for b, s in zip(bones, share):
        last = bones[-1]
        fwd = (rig.world(last).to_3x3() @ (rig.rest(last).to_3x3().inverted() @ Vector(forward))).normalized()
        want = (Vector(point) - rig.head(last)).normalized()
        q = fwd.rotation_difference(want)
        ang = min(math.degrees(q.angle) * s, limit)
        if ang < 1e-4: continue
        rig.turn(b, q.axis, ang)
