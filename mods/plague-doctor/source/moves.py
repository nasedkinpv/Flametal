# The Plague Doctor's moves: how tools/models/retarget_ual.py puts Quaternius' Universal Animation Library 1 and 2
# (CC0) onto this model's skeleton, and what it adds on top (mods/MODELS.md walks through it).
# Blender's axes: +x is the character's left, -y its front, +z up. Positions are written for the model at 0.95
# tiles tall and scaled by SC to the size it was made (prepare_model.py --height).
import math, random
from mathutils import Matrix, Vector

# model bone <- library bone, parents first. The model's "Right" bones stand on the character's left: they take the
# library's left (UAL1 .L, UAL2 _l) - bones matched by side, not by name.
_UAL1 = ["DEF-hips", "DEF-spine.001", "DEF-spine.003", "DEF-neck", "DEF-head",
         "DEF-shoulder.L", "DEF-upper_arm.L", "DEF-forearm.L", "DEF-hand.L",
         "DEF-shoulder.R", "DEF-upper_arm.R", "DEF-forearm.R", "DEF-hand.R",
         "DEF-thigh.L", "DEF-shin.L", "DEF-foot.L", "DEF-thigh.R", "DEF-shin.R", "DEF-foot.R"]
_UAL2 = ["pelvis", "spine_01", "spine_03", "neck_01", "Head",
         "clavicle_l", "upperarm_l", "lowerarm_l", "hand_l",
         "clavicle_r", "upperarm_r", "lowerarm_r", "hand_r",
         "thigh_l", "calf_l", "foot_l", "thigh_r", "calf_r", "foot_r"]
_MODEL = ["b_Pelvis_03", "b_Belly_010", "b_Chest_011", "b_Neck_012", "b_Face_013",
          "b_Shoulder_Right_022", "b_Arm_Upper_Right_023", "b_Arm_Lower_Right_024", "b_Hand_Right_025",
          "b_Shoulder_Left_014", "b_Arm_Upper_Left_015", "b_Arm_Lower_Left_016", "b_Hand_Left_00",
          "b_Leg_rIGHT_Upper_07", "b_Leg_Right_Lower_08", "b_Foot_Right_09", "b_Leg_Left_Upper_04", "b_Leg_Left_Lower_05", "b_Foot_Left_06"]
MAPS = {"ual": list(zip(_MODEL, _UAL1)), "ual2": list(zip(_MODEL, _UAL2))}
# Its hands are full: the staff in its right, the crow and the censer in its left. Held as it stands unless a move
# moves them.
HELD = {"staff": ["b_Shoulder_Left_014", "b_Arm_Upper_Left_015", "b_Arm_Lower_Left_016", "b_Hand_Left_00"],
        "crow": ["b_Shoulder_Right_022", "b_Arm_Upper_Right_023", "b_Arm_Lower_Right_024", "b_Hand_Right_025"]}
FEET = ("b_Foot_Left_06", "b_Foot_Right_09")
HOLD = "idle"   # its own idle's first frame is how it stands: the staff planted, the crow held up
STANCE = ["b_Belly_010", "b_Chest_011", "b_Neck_012", "b_Face_013"]   # ... and hunched: it walks hunched too
GROUND = ["b_Leg_Left_Upper_04", "b_Leg_Left_Lower_05", "b_Foot_Left_06", "b_Leg_rIGHT_Upper_07", "b_Leg_Right_Lower_08", "b_Foot_Right_09"]
# The base creature's own paces (its record's ArtResource dist, 4096 a tile): the Warlock's walk 778, run 1839,
# drunk walk 778 tiles/4096 a second. A clip that covers that at its own speed keeps its feet on the floor.
WALK, RUN = 778 / 4096, 1839 / 4096
# What lags and settles (stiffness, damping): its cape and robe's panels, the bell on its chest and the censer on its
# chains (hanging straight down whatever its hand does), the crow a little on its hand.
SPRINGS = [("b_Cape_043", 60, 9), ("b_Skirt_044", 70, 10), ("b_ChestCloth_Left_037", 90, 10), ("b_ChestCloth_Right_038", 90, 10),
           ("b_UpperCloth_Left_039", 120, 14), ("b_LowerCloth_Left_040", 80, 10), ("b_UpperCloth_Right_041", 120, 14),
           ("b_LowerCloth_Right_042", 80, 10), ("b_Bell_036", 50, 5, True), ("b_Accesoire_026", 35, 3.5, True),
           ("b_Crow_Body_034", 160, 16)]

X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)   # turning about +x by a positive angle bows forward, about +z looks left
STAFF, CROW, CROW_HEAD = "b_Staff_017", "b_Crow_Body_034", "b_Crow_Head_035"

def SC(rig): return rig.height / 0.95                   # the model's size against the one these numbers were set for
from model_common import ease, bump, wave        # tools/models/model_common.py (bump: up a..b, held, down c..d)

# --- the staff --------------------------------------------------------------------------------------------------
def staff_lying(rig, at):
    """The staff laid on the floor at its right side, its head to the front (it stands upright as it is held)."""
    rest = rig.rest(STAFF); p = rest.to_translation(); k = SC(rig)
    return Matrix.Translation(Vector((at[0] * k, at[1] * k, 0.015))) @ Matrix.Rotation(math.radians(90), 4, X) @ Matrix.Translation(-p) @ rest

def lay_staff(rig):
    rig.place(STAFF, staff_lying(rig, (-0.30, 0.04)))
    rig.shift(STAFF, (0, 0, 0.004 - rig.lowest(STAFF).z))   # resting on the floor, not in it

def drop_staff(rig, t, start, fall, state):
    """From `start` the staff leaves its hand and falls flat over `fall` seconds."""
    if t < start: return
    if "from" not in state: state["from"] = rig.world(STAFF)
    u = min((t - start) / fall, 1.0) ** 2           # falling: slow, then fast
    a, b = state["from"], staff_lying(rig, (-0.34, 0.10))
    rig.place(STAFF, Matrix.LocRotScale(a.to_translation().lerp(b.to_translation(), u), a.to_quaternion().slerp(b.to_quaternion(), u), a.to_scale()))
    if u >= 1: rig.shift(STAFF, (0, 0, 0.004 - rig.lowest(STAFF).z))

def staff_foot_to(rig, x, y, lift=0.0):
    """The staff turned in its hand so its foot goes to (x, y), `lift` over the floor, as near as its length lets it."""
    g = rig.head(STAFF); foot = rig.lowest(STAFF)
    length = (foot - g).length
    flat = math.hypot(x - g.x, y - g.y)
    z = max(lift, g.z - math.sqrt(max(length * length - flat * flat, 0.0)))
    rig.aim(STAFF, foot, Vector((x, y, z)))

def walking_stick(speed, planted=0.55, lift=0.05):
    """Walking: the staff's foot planted on the floor (going back with the floor, at the walk's own pace) for part of
    each stride, then swung forward to the next step, as a walking stick goes."""
    def go(rig, t, length, state):
        if "home" not in state:                     # where its foot stands as it stands
            f = rig.lowest(STAFF); state["home"] = (f.x, f.y)
        x, y0 = state["home"]
        stroke = speed * planted * length            # how far the floor goes by while it is down
        u = (t / length) % 1.0
        if u < planted:                               # down: going back with the floor
            y, z = y0 - stroke / 2 + stroke * (u / planted), 0.0
        else:                                         # swung forward to the next step
            v = ease((u - planted) / (1 - planted))
            y, z = y0 + stroke / 2 - stroke * v, lift * SC(rig) * math.sin(math.pi * v)
        staff_foot_to(rig, x, y, z)
    return go

def staff_above_floor(rig, t, length, state, move):
    """Wherever its hand goes, the staff's foot never goes through the floor. Held upright (kneeling) it slides up
    through its hand, its foot on the floor; held aslant it leans out over the floor instead."""
    if not move.get("floor", True): return
    foot, g = rig.lowest(STAFF), rig.head(STAFF)
    if foot.z >= 0.004: return
    up = (g - foot).normalized()
    if up.z > 0.8: rig.shift(STAFF, up * ((0.004 - foot.z) / up.z))
    else: rig.lift(STAFF, most=90, toward=(-0.6, -0.8, 0))   # out to its right and front

# --- the crow -----------------------------------------------------------------------------------------------------
# A bird's head goes in snaps - a quick turn, then still - and now and then it ruffles its feathers. How lively it is
# goes with what its master does.
CROW_MOOD = {"melee": "alert", "cast": "cast", "stunned": "startled", "fall_back": "startled", "in_hand": "startled",
             "die": "startled", "tortured": "startled", "sleep": "asleep", "pray": "calm", "drunk": "startled", "dance": "alert",
             "happy": "alert"}
def crow_life(rig, t, length, state, move):
    mood = CROW_MOOD.get(move["name"], "calm")
    if "crow" not in state:
        rnd = random.Random(move["name"])            # the same every time the move is made
        gap = {"alert": 0.45, "cast": 0.4, "startled": 0.3, "asleep": 9.0}.get(mood, 0.8)
        n = max(2, int(length / gap))
        times = [length * (j + rnd.uniform(0.15, 0.85)) / n for j in range(n)]   # spread out: one look done before the next
        if mood == "asleep": looks = [(0, 0) for _ in times]
        else:                                        # each look a turn of at most 70 degrees from the last
            looks, yaw = [], 0.0
            for _ in times:
                yaw = max(-55.0, min(55.0, yaw + rnd.uniform(-70, 70))); looks.append((yaw, rnd.uniform(-12, 22)))
        shakes = [] if mood == "asleep" else sorted(rnd.uniform(0.1, max(length - 0.5, 0.2)) for _ in range({"startled": 3, "cast": 2}.get(mood, 1)))
        state["crow"] = (times, looks, shakes)
    times, looks, shakes = state["crow"]
    i = max([j for j, s in enumerate(times) if s <= t], default=len(times) - 1)   # the look it last snapped to
    prev = looks[i - 1] if i > 0 else looks[-1]
    u = ease((t - times[i]) / 0.15) if times[i] <= t else 1.0
    yaw, pitch = prev[0] + (looks[i][0] - prev[0]) * u, prev[1] + (looks[i][1] - prev[1]) * u
    if mood == "asleep": pitch = 35                  # its head tucked down
    if mood == "cast":                               # it cries out as its master raises the staff
        k = bump(t, 0.0, 0.2, 0.5, 0.75); pitch, yaw = pitch + (-25 - pitch) * k, yaw * (1 - k)
    rig.turn(CROW_HEAD, Z, yaw)
    rig.turn(CROW_HEAD, X, pitch)
    for s in shakes:                                 # a ruffle: a quick shiver, its feathers fluffed out
        e = bump(t, s, s + 0.05, s + 0.3, s + 0.4)
        if e > 0:
            rig.turn(CROW, Y, 14 * e * math.sin(2 * math.pi * (t - s) / 0.09))
            rig.scale(CROW, 1 + 0.18 * e)

ALWAYS = [crow_life, staff_above_floor]

# --- the moves' own touches -----------------------------------------------------------------------------------------
def consult_crow(rig, t, length, state):             # idle 2: it lifts the censer and turns its head to the crow
    k = bump(t / length, 0.12, 0.3, 0.72, 0.9)
    rig.turn("b_Neck_012", Z, 26 * k)
    rig.turn("b_Face_013", Z, 12 * k)
    rig.turn("b_Face_013", Y, -10 * k)

def stagger(rig, t, length, state):                  # drunk: it reels from side to side, its head lolling
    rig.turn("b_Chest_011", Y, 9 * wave(t, length))
    rig.turn("b_Face_013", Y, 14 * wave(t, length, 0.25))
    rig.turn("b_Face_013", X, 8 + 6 * wave(t, length / 2))

def dazed(rig, t, length, state):                    # stunned: a slow sway, its head lolling round
    rig.turn("b_Belly_010", Y, 5 * wave(t, length))
    rig.turn("b_Chest_011", X, 8)
    rig.turn("b_Face_013", Y, 12 * wave(t, length / 2))
    rig.turn("b_Face_013", X, 10 + 8 * wave(t, length / 2, 0.25))

def peck(rig, t, length, state):                     # eating: its beak dips to its food between bites
    rig.turn("b_Face_013", X, 10 * max(0.0, wave(t, length / 2)))

def asleep(rig, t, length, state):                   # in its chair: slumped, breathing; its staff laid by
    rig.turn("b_Chest_011", X, 12 + 2 * wave(t, length))
    rig.turn("b_Neck_012", X, 18)
    rig.turn("b_Face_013", X, 26 + 3 * wave(t, length, 0.1))
    lay_staff(rig)

def at_bench(rig, t, length, state):                 # in the workshop: kneeling at its work, its staff laid by
    lay_staff(rig)

def upright(rig, bone, child, lean):
    """`bone` turned so that it points straight up from its head to `child`'s, leaning `lean` degrees forward."""
    want = rig.head(bone) + Matrix.Rotation(math.radians(lean), 3, X) @ Vector(Z)
    rig.aim(bone, rig.head(child), want)

def at_prayer(rig, t, length, state):                # in the temple (and the bath): kneeling upright, head bowed, breathing
    upright(rig, "b_Belly_010", "b_Neck_012", 10)
    rig.turn("b_Chest_011", X, 2 * wave(t, length))
    rig.turn("b_Neck_012", X, 18)
    rig.turn("b_Face_013", X, 16 + 4 * wave(t, length, 0.15))

def dying(rig, t, length, state):                    # it falls, and its staff with it
    drop_staff(rig, t, 0.55, 0.45, state)

def held(rig, t, length, state):                     # in the hand: by the scruff, below its origin (the pinch)
    e, k = "b_Everything_01", SC(rig)
    pinch = Vector((-0.03, 0.10, 0.80)) * k
    swing = Matrix.Rotation(math.radians(8 + 7 * wave(t, length / 2)), 4, X) @ Matrix.Rotation(math.radians(5 * wave(t, length)), 4, Y)
    rig.place(e, swing @ Matrix.Translation(-pinch) @ rig.world(e))   # turned about the pinch, the pinch at the origin
    rig.turn("b_Leg_Left_Upper_04", X, -12 + 22 * wave(t, length / 4))
    rig.turn("b_Leg_rIGHT_Upper_07", X, -12 - 22 * wave(t, length / 4))
    rig.turn("b_Leg_Left_Lower_05", X, 25 + 12 * wave(t, length / 4, 0.2))
    rig.turn("b_Leg_Right_Lower_08", X, 25 - 12 * wave(t, length / 4, 0.2))
    rig.turn("b_Arm_Upper_Left_015", Y, -10 + 12 * wave(t, length / 4, 0.1))
    rig.turn("b_Arm_Upper_Right_023", Y, 10 + 12 * wave(t, length / 4, 0.35))
    rig.turn("b_Face_013", X, 15)

# The moves the game plays (mods/MODELS.md lists them and when): which clips (UAL1 unless "ual2/"), which arms move,
# how long, and what is added.
MOVES = [
    {"name": "idle2", "clips": ["ual2/Idle_Lantern_Loop"], "arms": ["crow"], "overlay": consult_crow},
    {"name": "walk", "clips": ["Walk_Formal_Loop"], "pace": WALK, "overlay": walking_stick(WALK)},
    {"name": "run", "clips": ["Jog_Fwd_Loop"], "pace": RUN},
    {"name": "drunk", "clips": ["Walk_Loop"], "pace": WALK, "overlay": lambda rig, t, length, state: (stagger(rig, t, length, state), walking_stick(WALK, 0.5, 0.03)(rig, t, length, state))},
    # an overhead blow of the staff (the library's sword swing: its strike turns the arm 120 degrees in a frame, as fast as a blow is)
    {"name": "melee", "clips": ["Sword_Attack"], "arms": ["staff"]},
    # a spell: it raises its staff, holds, and thrusts it at the foe as the spell goes - about the base's cast delay
    # (the Warlock's 2.77 s and a turn) from when it chose to cast
    {"name": "cast", "clips": ["Spell_Simple_Enter", "Spell_Simple_Idle_Loop", "Spell_Simple_Shoot"], "arms": ["staff"], "seconds": 3.0, "once": True},
    {"name": "die", "clips": ["Death01"], "arms": ["staff", "crow"], "overlay": dying, "once": True, "floor": "hang"},   # lying on its robe: only the censer and staff kept above the floor
    {"name": "stunned", "clips": ["Idle_Loop"], "overlay": dazed},
    {"name": "fall_back", "clips": ["ual2/Hit_Knockback"], "arms": ["staff"], "once": True},
    {"name": "get_up", "clips": ["ual2/LayToIdle"], "arms": ["staff", "crow"], "once": True},
    {"name": "happy", "clips": ["Jump_Start", "Jump_Land"], "arms": ["staff"]},   # a hop, its staff raised
    {"name": "dance", "clips": ["Dance_Loop"], "arms": ["crow"]},
    {"name": "angry", "clips": ["ual2/Idle_No_Loop"], "arms": ["staff"]},
    {"name": "sleep", "clips": ["Sitting_Idle_Loop"], "overlay": asleep, "stretch": 1.6},
    {"name": "eat", "clips": ["ual2/Consume"], "arms": ["crow"], "overlay": peck, "stretch": 1.3},
    {"name": "drink", "clips": ["ual2/Consume"], "arms": ["crow"]},
    {"name": "research", "clips": ["Idle_Talking_Loop"], "arms": ["crow"]},
    # kneeling at the bench: the middle of a clip that kneels down, works and gets up again, its seam eased
    {"name": "manufacture", "clips": [("Fixing_Kneeling", 0.22, 0.82)], "arms": ["staff", "crow"], "overlay": at_bench},
    # kneeling still - the library has no kneeling loop: one pose of the kneeling clip, held, breathing
    {"name": "pray", "clips": [("Fixing_Kneeling", 0.45, 0.45)], "seconds": 4.0, "still": ["b_Chest_011", "b_Neck_012", "b_Face_013"], "overlay": at_prayer},
    {"name": "tortured", "clips": ["Push_Loop"], "arms": ["staff"]},
    {"name": "in_hand", "seconds": 3.2, "overlay": held, "floor": False},
]
