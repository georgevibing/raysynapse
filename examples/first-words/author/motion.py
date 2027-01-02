# SPDX-License-Identifier: MIT
"""Moves motion capture of a walking and talking woman to the joints of the speaker: Walk, Stop, Idle and Talk.

    python3 motion.py DOWNLOADS WORK

The takes come from the Open Motion Project of ACCAD, The Ohio State University (CC BY 3.0). Every joint of the speaker
rests without a turn, so a clip holds turns against the standing pose. Feet stay where they touch the ground. All clips
play in place: WORK/motion.json says how far the character has to travel. Eyes, face and hair are left to the game.
"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bvh import Take

downloads, work = sys.argv[1:3]
rest = {j["name"]: np.array(j["at"]) for j in json.load(open(os.path.join(work, "joints.json")))["joints"]}
parent = {j["name"]: j["parent"] for j in json.load(open(os.path.join(work, "joints.json")))["joints"]}
take = lambda name: Take(os.path.join(downloads, "accad_female1", "files", f"Female1_{name}.bvh"))
unit = lambda v: v / np.linalg.norm(v, axis=-1, keepdims=True)
smooth = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((np.asarray(x, float) - a) / (b - a), 0, 1))
FPS = 30
SOURCE = {"hips": "Hips", "spine": "ToSpine", "chest": "Spine", "upperChest": "Spine1", "neck": "Neck", "head": "Head"}
for s, side in (("L", "Left"), ("R", "Right")):
    SOURCE |= {f"shoulder.{s}": side + "Shoulder", f"upperArm.{s}": side + "Arm", f"lowerArm.{s}": side + "ForeArm", f"hand.{s}": side + "Hand",
               f"upperLeg.{s}": side + "UpLeg", f"lowerLeg.{s}": side + "Leg", f"foot.{s}": side + "Foot", f"toes.{s}": side + "ToeBase"}
JOINTS = list(SOURCE)


# ---- Turns -----------------------------------------------------------------------------------
def to_quat(m):  # x, y, z, w
    m = np.asarray(m)
    t = np.stack([1 + m[..., 0, 0] - m[..., 1, 1] - m[..., 2, 2], 1 - m[..., 0, 0] + m[..., 1, 1] - m[..., 2, 2], 1 - m[..., 0, 0] - m[..., 1, 1] + m[..., 2, 2],
                  1 + m[..., 0, 0] + m[..., 1, 1] + m[..., 2, 2]], -1)
    a, b, c = m[..., 2, 1] - m[..., 1, 2], m[..., 0, 2] - m[..., 2, 0], m[..., 1, 0] - m[..., 0, 1]
    d, e, f = m[..., 0, 1] + m[..., 1, 0], m[..., 0, 2] + m[..., 2, 0], m[..., 1, 2] + m[..., 2, 1]
    rows = np.stack([np.stack(r, -1) for r in ((t[..., 0], d, e, a), (d, t[..., 1], f, b), (e, f, t[..., 2], c), (a, b, c, t[..., 3]))], -2)
    k = t.argmax(-1)
    return unit(np.take_along_axis(rows, k[..., None, None].repeat(4, -1), -2)[..., 0, :])


def to_matrix(q):
    x, y, z, w = np.moveaxis(unit(np.asarray(q)), -1, 0)
    return np.stack([np.stack([1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)], -1), np.stack([2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)], -1),
                     np.stack([2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)], -1)], -2)


def between(a, b):  # The shortest turn from one direction to another.
    a, b = unit(np.asarray(a, float)), unit(np.asarray(b, float))
    return to_matrix(np.concatenate([np.cross(a, b), 1 + (a * b).sum(-1, keepdims=True)], -1))


def about(axis, degrees):
    a = np.radians(np.asarray(degrees, float)) / 2
    return to_matrix(np.concatenate([np.sin(a)[..., None] * unit(np.array(axis, float)), np.cos(a)[..., None]], -1))


def mix(a, b, t):  # Between two sets of turns.
    p, q = to_quat(a), to_quat(b)
    q = np.where((p * q).sum(-1, keepdims=True) < 0, -q, q)
    t = np.asarray(t, float)
    return to_matrix(p + (q - p) * t.reshape(t.shape + (1,) * (p.ndim - t.ndim)))


# ---- From the woman of the takes to the speaker ----------------------------------------------
stand = take("A01_Stand")
SIZE = (rest["upperLeg.L"][1] - rest["foot.L"][1]) / (44.1113 + 36.1829)  # By the length of the legs.
level = {n: stand.at[:, stand[SOURCE[n]], 1].mean() for n in JOINTS}
level["hips"] += .2  # Centimetres. Her knees never lock.
bone = lambda n, child: unit(rest[child] - rest[n])
fix = {n: np.eye(3) for n in JOINTS}
for s, side, x in (("L", "Left", 1), ("R", "Right", -1)):  # Her limbs rest hanging. Those of the takes rest stretched out to the sides.
    offset = lambda name: stand.offsets[stand[side + name]]
    fix[f"upperArm.{s}"] = between(bone(f"upperArm.{s}", f"lowerArm.{s}"), offset("ForeArm"))
    fix[f"lowerArm.{s}"] = between(bone(f"lowerArm.{s}", f"hand.{s}"), offset("Hand"))
    fix[f"hand.{s}"] = between(bone(f"hand.{s}", f"middle1.{s}"), [x, 0, 0]) @ about([0, 1, 0], x * 14)
    fix[f"upperLeg.{s}"] = between(bone(f"upperLeg.{s}", f"lowerLeg.{s}"), offset("Leg"))
    fix[f"lowerLeg.{s}"] = between(bone(f"lowerLeg.{s}", f"foot.{s}"), offset("Foot"))
    for n in ("Foot", "ToeBase"):  # Flat when she stands.
        m = to_matrix(to_quat(stand.turned[:, stand[side + n]]).mean(0))
        yaw = np.degrees(np.arctan2(m[0, 2], m[2, 2]))
        fix[{"Foot": "foot", "ToeBase": "toes"}[n] + "." + s] = m.T @ about([0, 1, 0], yaw)
# A straight look: the head and the neck of the takes lean a little when she stands.
for n in ("neck", "head"):
    m = to_matrix(to_quat(stand.turned[:, stand[SOURCE[n]]]).mean(0))
    print(n, "leans", np.degrees(np.arctan2(-m[1, 2], m[2, 2])).round(1), "degrees when she stands")
    fix[n] = m.T @ mix(np.eye(3), m, .25)


class Clip:
    """Turns in the world for every joint, the place of the hips and of both ankles, frame by frame."""

    def __init__(self, t, first, last):
        self.turned = np.stack([t.turned[first:last, t[SOURCE[n]]] @ fix[n] for n in JOINTS], 1)
        hips = t.at[first:last, t["Hips"]]
        self.hips = np.column_stack([hips[:, 0] * SIZE, rest["hips"][1] + (hips[:, 1] - level["hips"]) * SIZE, hips[:, 2] * SIZE])
        self.feet = {}
        for s in "LR":
            a = t.at[first:last, t[SOURCE[f"foot.{s}"]]]
            self.feet[s] = np.column_stack([a[:, 0] * SIZE, rest[f"foot.{s}"][1] + (a[:, 1] - level[f"foot.{s}"]) * SIZE, a[:, 2] * SIZE])
        self.touch = {s: self.contact(t, first, last, side) for s, side in (("L", "Left"), ("R", "Right"))}

    @staticmethod
    def contact(t, first, last, side):  # Slow and low: it stands on the ground.
        a, b = [np.linalg.norm(np.gradient(t.at[:, t[side + n]], axis=0), axis=1) * t.fps / 100 for n in ("Foot", "ToeBase")]
        return (np.minimum(a, b) < .22)[first:last]

    def __len__(self):
        return len(self.hips)

    def copy(self):
        c = object.__new__(Clip)
        c.turned, c.hips, c.feet, c.touch = self.turned.copy(), self.hips.copy(), {s: f.copy() for s, f in self.feet.items()}, {s: f.copy() for s, f in self.touch.items()}
        return c

    def aim(self, degrees, middle):  # Turns the whole clip about a point on the ground.
        r = about([0, 1, 0], degrees)
        self.turned = r @ self.turned
        for p in (self.hips, *self.feet.values()):
            p[:] = (p - middle) @ r.T
        return self

    def cut(self, first, last):
        c = self.copy()
        c.turned, c.hips = c.turned[first:last], c.hips[first:last]
        c.feet, c.touch = {s: f[first:last] for s, f in c.feet.items()}, {s: f[first:last] for s, f in c.touch.items()}
        return c

    def blend(self, other, share):  # share: how much of the other clip shows in each frame.
        c, share = self.copy(), np.asarray(share, float)
        c.turned = mix(self.turned, other.turned, share)
        c.hips = self.hips + (other.hips - self.hips) * share[:, None]
        c.feet = {s: self.feet[s] + (other.feet[s] - self.feet[s]) * share[:, None] for s in "LR"}
        return c


def runs(flags):
    out, start = [], None
    for i, f in enumerate([*flags, False]):
        if f and start is None:
            start = i
        elif not f and start is not None:
            out.append((start, i))
            start = None
    return out


SOLE = {}  # Heel, ball and tip of the toes under each ankle, for a flat foot.
for s in "LR":
    ankle, ball = rest[f"foot.{s}"], rest[f"toes.{s}"]
    SOLE[s] = np.array([[0, -ankle[1], -.042], [ball[0] - ankle[0], -ankle[1], ball[2] - ankle[2]], [(ball[0] - ankle[0]) * 1.3, -ankle[1], ball[2] - ankle[2] + .045]])


def sole(clip, s):  # Where the three points lie, seen from the ankle: frames, points, 3.
    foot, toes = [clip.turned[:, JOINTS.index(f"{n}.{s}")] for n in ("foot", "toes")]
    ball = rest[f"toes.{s}"] - rest[f"foot.{s}"]
    return np.stack([foot @ SOLE[s][0], foot @ SOLE[s][1], foot @ ball + toes @ (SOLE[s][2] - ball)], 1)


def plant(clip):
    """While a foot carries, the part of the sole that is lowest stays where it is, so the foot rolls and never slides."""
    for s in "LR":
        f, points = clip.feet[s], sole(clip, s)
        lowest = -points[..., 1].min(1)  # The height of the ankle that puts the sole on the ground.
        change, known = np.zeros((len(clip), 3)), np.zeros(len(clip), bool)
        for a, b in runs(clip.touch[s]):
            if b - a < 4:
                continue
            carry = np.exp((points[a:b, :, 1].min(1, keepdims=True) - points[a:b, :, 1]) / .004)
            carry /= carry.sum(1, keepdims=True)
            step = -(np.diff(points[a:b], axis=0) * ((carry[1:] + carry[:-1]) / 2)[..., None]).sum(1)
            way = np.concatenate([np.zeros((1, 3)), np.cumsum(step, 0)])
            way += (f[a:b] - way).mean(0)
            change[a:b, [0, 2]] = (way - f[a:b])[:, [0, 2]]
            change[a:b, 1] = lowest[a:b] - f[a:b, 1]
            known[a:b] = True
        index = np.nonzero(known)[0]
        for k in range(3):
            if len(index):
                change[:, k] = np.interp(np.arange(len(clip)), index, change[index, k])
        f += change
        f[:, 1] = np.maximum(f[:, 1], lowest + np.where(known, 0, .004))


LEG = {s: (np.linalg.norm(rest[f"lowerLeg.{s}"] - rest[f"upperLeg.{s}"]), np.linalg.norm(rest[f"foot.{s}"] - rest[f"lowerLeg.{s}"])) for s in "LR"}


def solve(clip, loop=False):
    """Local turns for every joint. The legs bend so that each ankle comes to its place."""
    world = {n: clip.turned[:, k].copy() for k, n in enumerate(JOINTS)}
    hips, most = clip.hips.copy(), 0
    drop = np.zeros(len(hips))  # Lower the hips smoothly where a leg would be too short for its step.
    for s in "LR":
        hip = hips + world["hips"] @ (rest[f"upperLeg.{s}"] - rest["hips"])
        across = np.linalg.norm((clip.feet[s] - hip)[:, [0, 2]], axis=1)
        drop = np.maximum(drop, hip[:, 1] - clip.feet[s][:, 1] - np.sqrt((sum(LEG[s]) * .998) ** 2 - across ** 2))
    wide = np.concatenate([drop[-7:-1], drop, drop[1:7]]) if loop else np.pad(drop, 6, mode="edge")
    wide = np.max([np.roll(wide, k) for k in range(-3, 4)], 0)
    hips[:, 1] -= np.convolve(wide, np.hanning(9)[1:-1] / np.hanning(9).sum(), "same")[6:-6]
    for s in "LR":
        up, low, foot = f"upperLeg.{s}", f"lowerLeg.{s}", f"foot.{s}"
        a, b = LEG[s]
        hip = hips + world["hips"] @ (rest[up] - rest["hips"])
        knee_way = world[up] @ (rest[low] - rest[up])
        to = clip.feet[s] - hip
        long = np.linalg.norm(to, axis=1)
        most = max(most, (long / (a + b)).max())
        reach = np.minimum(long, (a + b) * .9995)
        way = unit(to)
        pole = knee_way - (knee_way * way).sum(1, keepdims=True) * way
        weak = np.linalg.norm(pole, axis=1) < .012  # A leg that is almost straight bends towards the toes.
        pole = np.where(weak[:, None], pole + world[foot][:, :, 2] * .02, pole)
        pole = unit(pole - (pole * way).sum(1, keepdims=True) * way)
        along = (a * a - b * b + reach ** 2) / (2 * reach)
        knee = way * along[:, None] + pole * np.sqrt(np.maximum(a * a - along ** 2, 0))[:, None]
        world[up] = between(knee_way, knee) @ world[up]
        shin = world[low] @ (rest[foot] - rest[low])
        world[low] = between(shin, way * reach[:, None] - knee) @ world[low]
    local = {n: world[n] if parent[n] not in world else np.swapaxes(world[parent[n]], -1, -2) @ world[n] for n in JOINTS}
    q = np.stack([to_quat(local[n]) for n in JOINTS], 1)
    for i in range(1, len(q)):
        q[i] = np.where((q[i] * q[i - 1]).sum(-1, keepdims=True) < 0, -q[i], q[i])
    return q, hips, most


def soften(x, sigma, loop=False):  # Removes marker jitter.
    n = int(3 * sigma) + 1
    k = np.exp(-(np.arange(-n, n + 1) / sigma) ** 2 / 2)
    y = np.concatenate([x[-n - 1:-1], x, x[1:n + 1]]) if loop else np.concatenate([np.repeat(x[:1], n, 0), x, np.repeat(x[-1:], n, 0)])
    return np.apply_along_axis(lambda v: np.convolve(v, k / k.sum(), "valid"), 0, y)


def looped(clip, whole, first, length, fade):
    """length + 1 frames, the last like the first: near its end the clip becomes what came before its start."""
    now, before = whole.cut(first, first + length + 1), whole.cut(first - length, first + 1)
    return now, before


# ---- Walk ------------------------------------------------------------------------------------
walk = take("B03_Walk1")
raw = Clip(walk, 0, len(walk.at))
way = raw.hips[150] - raw.hips[40]
raw.aim(-np.degrees(np.arctan2(way[0], way[2])), raw.hips[60] * [1, 0, 1])
plant(raw)
best = min(((np.abs(to_quat(raw.turned[a]) * np.sign((to_quat(raw.turned[a]) * to_quat(raw.turned[a + n])).sum(-1, keepdims=True)) - to_quat(raw.turned[a + n])).sum()
             + 8 * np.abs(raw.hips[a, :2] - raw.hips[a + n, :2]).sum(), a, n) for a in range(48, 130) for n in range(34, 43)))
_, first, length = best
SPEED = (raw.hips[first + length, 2] - raw.hips[first, 2]) / length * FPS
print("walk: frames", first, "to", first + length, "difference", round(best[0], 3), "speed", round(SPEED, 3), "m/s, a step every", round(length / FPS / 2, 3), "s")


def cycle(start):  # One cycle from any frame of the take, in place, the end like the beginning.
    c = raw.cut(start, start + length + 1)
    early = raw.cut(start - length, start + 1)
    middle = raw.hips[start:start + length + 1].mean(0) * [1, 0, 0]
    for clip, shift in ((c, 0), (early, length)):
        for p in (clip.hips, *clip.feet.values()):
            p -= middle + np.outer(np.arange(-shift, length + 1 - shift), [0, 0, SPEED / FPS]) + [0, 0, raw.hips[start, 2]]
    c = c.blend(early, smooth(length - 12, length, np.arange(length + 1)))
    three = object.__new__(Clip)  # Joining the ends moved the feet a little. Set them down again, over three cycles.
    chain = lambda x: np.concatenate([x[:-1]] * 3 + [x[-1:]])
    three.turned, three.hips, three.feet, three.touch = chain(c.turned), chain(c.hips), {s: chain(c.feet[s]) for s in "LR"}, {s: chain(c.touch[s]) for s in "LR"}
    on = np.outer(np.arange(3 * length + 1), [0, 0, SPEED / FPS])
    for s in "LR":
        three.feet[s] += on
    plant(three)
    for s in "LR":
        c.feet[s] = (three.feet[s] - on)[length:2 * length + 1]
    return c


# ---- Stop ------------------------------------------------------------------------------------
halt = take("B02_WalkToStandT2")
last = Clip(halt, 0, len(halt.at))
way = last.hips[70] - last.hips[10]
last.aim(-np.degrees(np.arctan2(way[0], way[2])), last.hips[-8] * [1, 0, 1])
plant(last)
near = lambda a, b: np.abs(to_quat(a) * np.sign((to_quat(a) * to_quat(b)).sum(-1, keepdims=True)) - to_quat(b)).sum()
# Two steps before she stands, where the walk looks most like the take.
_, START, phase = min((near(raw.turned[k], last.turned[j]) + near(raw.turned[k + 3], last.turned[j + 3]), j, k) for j in range(68, 80) for k in range(first, first + length))
print("she stops from frame", START, "of the take, which is like frame", phase, "of the walk, difference", round(_, 2))
walking = cycle(phase)

# ---- Idle ------------------------------------------------------------------------------------
sway = take("A02_Sway")
calm = Clip(sway, 0, len(sway.at))
for s in "LR":
    calm.touch[s][:] = True
plant(calm)
span = [(near(calm.turned[a], calm.turned[a + n]) + 30 * np.abs(calm.hips[a] - calm.hips[a + n]).sum() + 6 * near(calm.turned[a + 3], calm.turned[a]) + 6 * near(calm.turned[a + n + 3], calm.turned[a + n]), a, n)
        for n in range(210, 285, 3) for a in range(30, len(calm) - n - 4, 3)]
_, a, n = min(span)
print("idle: frames", a, "to", a + n, round(n / FPS, 2), "s, difference", round(min(span)[0], 3))
middle = (calm.feet["L"].mean(0) + calm.feet["R"].mean(0)) / 2 * [1, 0, 1]
calm.aim(0, middle)
# This take exaggerates the sway. A third of it is a natural weight shift.
still_ = Clip(stand, 0, len(stand.at))
straight = calm.copy()
straight.turned = np.repeat(to_matrix(to_quat(still_.turned).mean(0))[None], len(calm), 0)
straight.hips = np.repeat((still_.hips - (still_.feet["L"] + still_.feet["R"]) / 2 * [1, 0, 1]).mean(0)[None], len(calm), 0)
calm = straight.blend(calm, np.full(len(calm), .33))
FADE = 26
idle, early = calm.cut(a, a + n + 1), calm.cut(a - 30, a + 1)
padded = idle.copy()
padded.turned[-31:], padded.hips[-31:] = early.turned, early.hips
idle = idle.blend(padded, smooth(n - FADE, n, np.arange(n + 1)))
feet = {s: idle.feet[s].mean(0) for s in "LR"}
for s in "LR":
    idle.feet[s][:] = feet[s] * [1, 0, 1] + [0, rest[f"foot.{s}"][1], 0]
    foot = JOINTS.index(f"foot.{s}")
    yaw = np.degrees(np.arctan2(idle.turned[:, foot, 0, 2], idle.turned[:, foot, 2, 2])).mean()
    idle.turned[:, foot] = idle.turned[:, foot + 1] = about([0, 1, 0], yaw)  # Flat soles.
    print("  foot", s, "at", idle.feet[s][0].round(3), "turned", yaw.round(1))
# The head stays to the front, where procedural gaze starts from. Breathing is slightly amplified.
for n_, share in (("neck", .45), ("head", .7)):
    k = JOINTS.index(n_)
    idle.turned[:, k] = mix(idle.turned[:, k], np.repeat(np.eye(3)[None], len(idle), 0), np.full(len(idle), share))
breath = np.sin(2 * np.pi * 2 * np.arange(len(idle)) / (len(idle) - 1))
for n_, lift in (("chest", -.55), ("upperChest", -.9)):
    k = JOINTS.index(n_)
    idle.turned[:, k] = idle.turned[:, k] @ about([1, 0, 0], lift * breath)
for s, x in (("L", 1), ("R", -1)):
    k = JOINTS.index(f"shoulder.{s}")
    idle.turned[:, k] = idle.turned[:, k] @ about([0, 0, 1], x * .8 * breath)

# ---- Stop, joined to both --------------------------------------------------------------------
stop = last.cut(START, len(last) - 3)
JOIN, SETTLE = 9, len(stop)
steps = np.arange(SETTLE)
travel = 0
feet_end = (last.feet["L"][-6:].mean(0) + last.feet["R"][-6:].mean(0)) / 2
for p in (stop.hips, *stop.feet.values()):
    p -= feet_end * [1, 0, 1]
D = walking.hips[0, 2] - stop.hips[0, 2]  # From here to where she stands.
TIME = 2 * D / SPEED  # Constant deceleration.
t = steps / FPS
travel = np.where(t < TIME, SPEED * t - SPEED * t * t / (2 * TIME), D)
print("stop:", round((SETTLE - 1) / FPS, 2), "s, travels", round(D, 3), "m and stands after", round(TIME, 2), "s")
for p in (stop.hips, *stop.feet.values()):
    p[:, 2] += D  # The place in the world, from where the clip begins.
long_walk = walking.copy()
again = 1 + SETTLE // length
for name in ("turned", "hips"):
    x = getattr(walking, name)
    setattr(long_walk, name, np.concatenate([x[:-1]] * (again + 1))[:SETTLE])
long_walk.feet = {s: np.concatenate([walking.feet[s][:-1]] * (again + 1))[:SETTLE] for s in "LR"}
for p in (long_walk.hips, *long_walk.feet.values()):
    p[:, 2] += SPEED * t
stop = stop.blend(long_walk, 1 - smooth(0, JOIN, steps))
stop.touch = {s: f[START:len(last) - 3] for s, f in last.touch.items()}
ending = idle.cut(0, 1)
still = stop.copy()
still.turned = np.repeat(ending.turned, SETTLE, 0)
still.hips = np.repeat(ending.hips, SETTLE, 0) + [0, 0, D]
stop = stop.blend(still, smooth(SETTLE - 24, SETTLE - 1, steps))
# Both feet come down where Idle has them.
for s in "LR":
    a, b = runs(stop.touch[s])[-1]
    landed = stop.feet[s][a + 2:].mean(0)
    move = (idle.feet[s][0] + [0, 0, D] - landed) * [1, 0, 1]
    before = runs(stop.touch[s])[-2][1] if len(runs(stop.touch[s])) > 1 else 0
    stop.feet[s] += move * smooth(before, a, steps)[:, None]
    stop.feet[s][a + 2:, [0, 2]] = (idle.feet[s][0] + [0, 0, D])[[0, 2]]
    low = smooth(a, a + 8, steps)[:, None]
    stop.feet[s][:, 1:2] += (rest[f"foot.{s}"][1] - stop.feet[s][:, 1:2]) * low
    for k in (JOINTS.index(f"foot.{s}"), JOINTS.index(f"toes.{s}")):
        stop.turned[:, k] = mix(stop.turned[:, k], np.repeat(idle.turned[:1, k], SETTLE, 0), smooth(a, a + 8, steps))
    print("  foot", s, "lands after", round(a / FPS, 2), "s, moved by", move.round(3))
for p in (stop.hips, *stop.feet.values()):
    p[:, 2] -= travel

# ---- Talk ------------------------------------------------------------------------------------
speech = take("D3_ConversationGestures")
GESTURE = (738, 858)
talk = Clip(speech, *GESTURE)
steps = np.arange(len(talk))
turned = idle.turned[steps % (len(idle) - 1)]
rest_of = Clip(speech, 1, 2)
share = smooth(0, 14, steps) * smooth(len(talk) - 1, len(talk) - 16, steps)
base = idle.cut(0, 1)
quiet = talk.copy()
quiet.turned, quiet.hips = np.repeat(base.turned, len(talk), 0), np.repeat(base.hips, len(talk), 0)
talk.hips += (quiet.hips[0] - talk.hips[[0, -1]].mean(0))
talk = quiet.blend(talk, share)
for s in "LR":
    talk.feet[s] = np.repeat(idle.feet[s][:1], len(talk), 0)
    for n_ in (f"foot.{s}", f"toes.{s}"):
        k = JOINTS.index(n_)
        talk.turned[:, k] = idle.turned[0, k]
for n_, much in (("neck", .4), ("head", .6)):
    k = JOINTS.index(n_)
    talk.turned[:, k] = mix(talk.turned[:, k], np.repeat(base.turned[:, k], len(talk), 0), np.full(len(talk), much))

# ---- Written ---------------------------------------------------------------------------------
out = {}
raised = np.clip((talk.turned[:, JOINTS.index("lowerArm.R")] @ unit(rest["hand.R"] - rest["lowerArm.R"]))[:, 1] + .75, 0, 1.2) / 1.2
for name, clip, loop in (("Idle", idle, True), ("Walk", walking, True), ("Stop", stop, False), ("Talk", talk, True)):
    q, hips, most = solve(clip, loop)
    q = soften(q, .8 if name in ("Walk", "Stop") else 1.4, loop)
    hips = soften(hips, .8 if name in ("Walk", "Stop") else 1.4, loop)
    if name == "Stop":  # Exactly the ends of its neighbours.
        w, i = [solve(c, True) for c in (walking, idle)]
        for k in range(4):
            f = 1 - k / 4
            for values, a, b in ((q, w[0], i[0]), (hips, w[1], i[1])):
                values[k] = values[k] * (1 - f) + np.where((values[k] * a[k]).sum(-1, keepdims=True) < 0, -a[k], a[k]) * f if values is q else values[k] * (1 - f) + a[k] * f
                values[-1 - k] = values[-1 - k] * (1 - f) + np.where((values[-1 - k] * b[0]).sum(-1, keepdims=True) < 0, -b[0], b[0]) * f if values is q else values[-1 - k] * (1 - f) + b[0] * f
    q, names = unit(q), list(JOINTS)
    if name == "Talk":  # The hand opens as it rises.
        for finger, much in (("index", 1), ("middle", .85), ("ring", .7), ("little", .6)):
            for part, degrees in ((1, 10), (2, 17), (3, 9)):
                turns = about([-.25, 0, 1], -degrees * much * soften(raised[:, None], 3)[:, 0])
                q = np.concatenate([q, to_quat(turns)[:, None]], 1)
                names.append(f"{finger}{part}.R")
    if loop:
        q[-1] = np.where((q[0] * q[-1]).sum(-1, keepdims=True) < 0, -q[0], q[0])
        hips[-1] = hips[0]
    out |= {f"{name}.t": np.arange(len(q)) / FPS, f"{name}.q": q, f"{name}.p": hips - rest["hips"] + rest["hips"], f"{name}.joints": np.array(names)}
    print(f"{name}: {(len(q) - 1) / FPS:.2f} s, {len(names)} joints, legs stretched to {most * 100:.1f} %")
np.savez(os.path.join(work, "clips.npz"), **{k: np.ascontiguousarray(v) for k, v in out.items()})
json.dump({"walkSpeed": SPEED, "stop": {"seconds": (SETTLE - 1) / FPS, "distance": D, "slowsFor": TIME, "travel": "speed * t - speed * t * t / (2 * slowsFor), and distance from then on"}}, open(os.path.join(work, "motion.json"), "w"), indent=1)
