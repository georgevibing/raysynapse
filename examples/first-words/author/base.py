# SPDX-License-Identifier: MIT
# The body: MakeHuman's CC0 mesh, moved by its shapes, with its joints, weights and facial units. The person is
# fictional. Points are in decimetres, +Y up and +Z out of the face, as in MakeHuman.
import json
import os

import numpy as np

METRE = .1  # A decimetre in metres.
# Left is the person's own left, +X. The names are those of ARKit.
SHAPES = ["browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
          "cheekSquintRight", "eyeBlinkLeft", "eyeBlinkRight", "eyeLookDownLeft", "eyeLookDownRight", "eyeLookInLeft", "eyeLookInRight",
          "eyeLookOutLeft", "eyeLookOutRight", "eyeLookUpLeft", "eyeLookUpRight", "eyeSquintLeft", "eyeSquintRight", "eyeWideLeft",
          "eyeWideRight", "jawForward", "jawLeft", "jawOpen", "jawRight", "mouthClose", "mouthDimpleLeft", "mouthDimpleRight",
          "mouthFrownLeft", "mouthFrownRight", "mouthFunnel", "mouthLeft", "mouthLowerDownLeft", "mouthLowerDownRight", "mouthPressLeft",
          "mouthPressRight", "mouthPucker", "mouthRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper",
          "mouthSmileLeft", "mouthSmileRight", "mouthStretchLeft", "mouthStretchRight", "mouthUpperUpLeft", "mouthUpperUpRight",
          "noseSneerLeft", "noseSneerRight", "tongueOut"]


def load_obj(path):
    points, uvs, faces, group = [], [], [], ""
    for line in open(path, encoding="utf8"):
        word = line.split()
        if not word:
            continue
        if word[0] == "v":
            points.append([float(x) for x in word[1:4]])
        elif word[0] == "vt":
            uvs.append([float(x) for x in word[1:3]])
        elif word[0] == "g":
            group = word[1]
        elif word[0] == "f":
            corners = [c.split("/") for c in word[1:]]
            faces.append((group, [int(c[0]) - 1 for c in corners], [int(c[1]) - 1 for c in corners]))
    return np.array(points), np.array(uvs), faces


def load_target(path, count):
    out = np.zeros((count, 3))
    for line in open(path, encoding="utf8"):
        if line[0] != "#" and line.strip():
            i, x, y, z = line.split()
            out[int(i)] += float(x), float(y), float(z)
    return out


# Shares of MakeHuman's shapes. "both" moves the left and the right side, a little unevenly, as in every face.
SHAPE = {
    "macrodetails/universal-female-young-averagemuscle-averageweight": 1,
    "macrodetails/african-female-young": .16, "macrodetails/asian-female-young": .26, "macrodetails/caucasian-female-young": .58,
    "head/head-oval": .35, "head/head-age-incr": .2, "head/head-scale-depth-incr": .1,
    "chin/chin-width-decr": .12, "chin/chin-bones-decr": .2, "chin/chin-prominent-incr": .22, "chin/chin-height-incr": .1,
    "forehead/forehead-scale-vert-decr": .15,
    "nose/nose-width2-decr": .28, "nose/nose-hump-incr": .22, "nose/nose-point-width-decr": .25, "nose/nose-nostrils-width-decr": .22,
    "mouth/mouth-upperlip-volume-incr": .18, "mouth/mouth-lowerlip-volume-incr": .16, "mouth/mouth-scale-horiz-incr": .12,
    "mouth/mouth-angles-up": .26, "eyebrows/eyebrows-angle-up": .15, "eyebrows/eyebrows-trans-up": .08, "neck/neck-scale-horiz-decr": .1,
}
BOTH = {"cheek/cheek-bones-incr": (.35, -.08), "cheek/cheek-volume-decr": (.16, .1), "eyes/eye-height2-decr": (.05, .2), "eyes/eye-corner2-up": (.12, -.1),
        "ears/ear-scale-decr": (.45, .05), "ears/ear-wing-decr": (.35, -.1)}
# The lids of the speaker are new and move by themselves (eyes.py). Of these units only a little stays, for the skin around.
QUIET = {"eyeBlink": .25, "eyeLook": .25, "eyeWide": .45, "eyeSquint": .8}


class Person:
    def __init__(self, core, packs):
        self.packs = packs
        data = os.path.join(core, "makehuman", "data")
        self.points, self.uv, self.faces = load_obj(os.path.join(data, "3dobjs", "base.obj"))
        count = len(self.points)
        shape = lambda name, weight: weight * load_target(os.path.join(data, "targets", name + ".target"), count)
        for name, weight in SHAPE.items():
            self.points += shape(name, weight)
        for name, (weight, uneven) in BOTH.items():
            folder, part = name.split("/")
            self.points += shape(f"{folder}/l-{part}", weight * (1 + uneven)) + shape(f"{folder}/r-{part}", weight * (1 - uneven))
        self.units = {n: load_target(os.path.join(packs, "faceunits01", "files", "targets", "faceunits", n + ".target"), count) for n in SHAPES}
        for n in SHAPES:
            self.units[n] *= next((v for k, v in QUIET.items() if n.startswith(k)), 1)

        self.bones = json.load(open(os.path.join(data, "rigs", "default.mhskel"), encoding="utf8"))
        self.names = list(self.bones["bones"])
        self.index = {n: i for i, n in enumerate(self.names)}
        self.joint = {n: self.points[self.bones["joints"][n + "____head"]].mean(0) for n in self.names}
        self.tail = {n: self.points[self.bones["joints"][n + "____tail"]].mean(0) for n in self.names}
        weights = np.zeros((count, len(self.names)))
        for n, pairs in json.load(open(os.path.join(data, "rigs", "default_weights.mhw"), encoding="utf8"))["weights"].items():
            for i, w in pairs:
                weights[i, self.index[n]] = w
        total = weights.sum(1, keepdims=True)
        self.weights = np.divide(weights, total, out=np.zeros_like(weights), where=total > 0)
        self.weights[total[:, 0] == 0, self.index["root"]] = 1

    def parent(self, n):
        return self.bones["bones"][n]["parent"]

    def fit(self, pack, folder, name, mesh=None):
        """Clothes, teeth, lashes and brows name three points of the body and a distance from them."""
        path = os.path.join(self.packs, pack, "files", folder, name)
        files = os.listdir(path)
        points, uvs, faces = load_obj(os.path.join(path, next(f for f in files if f.endswith(".obj"))))
        scale, rows, hidden, part = np.ones(3), [], [], ""
        for line in open(os.path.join(path, next(f for f in files if f.endswith(".mhclo"))), encoding="utf8", errors="replace"):
            word = line.split()
            if not word or word[0][0] == "#":
                continue
            if word[0][1:] == "_scale":
                axis = "xyz".index(word[0][0])
                scale[axis] = abs(self.points[int(word[1])][axis] - self.points[int(word[2])][axis]) / float(word[3])
            elif word[0] == "verts":
                part = "verts"
            elif word[0] == "delete_verts":
                part = "delete"
            elif part == "verts" and word[0].lstrip("-").isdigit():
                rows.append([float(x) for x in word])
            elif part == "delete":
                last, span = None, False
                for x in word:
                    if x == "-":
                        span = True
                        continue
                    hidden.extend(range(last + 1, int(x) + 1) if span else [int(x)])
                    last, span = int(x), False
        n = len(rows)
        at, share, offset = np.zeros((n, 3), int), np.zeros((n, 3)), np.zeros((n, 3))
        for i, r in enumerate(rows):
            if len(r) == 1:
                at[i], share[i] = int(r[0]), (1, 0, 0)
            else:
                at[i], share[i], offset[i] = [int(x) for x in r[:3]], r[3:6], r[6:9]
        carry = lambda values: np.einsum("nk,nkd->nd", share, values[at])  # What the body does, the part does.
        kept = np.clip(share, 0, None)
        kept /= kept.sum(1, keepdims=True)
        return {"points": carry(self.points) + offset * scale, "uv": uvs, "faces": faces, "hidden": set(hidden),
                "weights": np.einsum("nk,nkd->nd", kept, self.weights[at]), "units": {n: carry(d) for n, d in self.units.items()}}
