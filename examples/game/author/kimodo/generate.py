# SPDX-License-Identifier: MIT
"""Generate original railway-clerk skeletal takes offline from analytic targets.

Python 3.12, numpy, scipy, PyTorch 2.10.0+cu128, Kimodo e1c219c99b4b94ba48be1fb6a1cbc64ecee4c954.
Use a local checkpoint of nvidia/Kimodo-SOMA-RP-v1.2
(snapshot 0e3c89024d896064b6851201373f7834784a386b). See README.md.
Run python -B generate.py --prepare then python -B generate.py.
All outputs go into the current working directory. No source performances.
"""

import argparse
import json
import math
import os
from pathlib import Path

# Offline flags must be set before importing Kimodo and its Hub client.
for key in [
    "HF_HUB_OFFLINE",
    "TRANSFORMERS_OFFLINE",
    "HF_HUB_DISABLE_TELEMETRY",
    "HF_HUB_DISABLE_XET",
    "DO_NOT_TRACK",
]:
    os.environ[key] = "1"
import kimodo  # noqa: E402
import numpy as np  # noqa: E402
import torch  # noqa: E402
from kimodo.constraints import load_constraints_lst  # noqa: E402
from kimodo.skeleton import SOMASkeleton30, SOMASkeleton77  # noqa: E402
from scipy.spatial.transform import Rotation as R  # noqa: E402

MODEL = "Kimodo-SOMA-RP-v1.2"
SEED = 71303
SAMPLES = 6
STEPS = 48
ns = {"walk": 177, "salute": 88, "idle": 121}
outmap = {"Hips": "Hips", "Chest": "Chest", "Neck": "Neck1", "Head": "Head"}
for letter, side in zip("LR", ["Left", "Right"]):
    for dst, src in zip(
        ["Shoulder", "Elbow", "Wrist", "Hip", "Knee", "Ankle", "Toe"],
        ["Arm", "ForeArm", "Hand", "Leg", "Shin", "Foot", "ToeBase"],
    ):
        outmap[dst + "." + letter] = side + src
sk = SOMASkeleton30()
p = sk.neutral_joints.cpu().numpy().astype(float)
parents = sk.joint_parents.tolist()
eye = np.eye(3)
sin, cos, pi = math.sin, math.cos, math.pi
A = np.array


def direction(vec):
    return vec / np.linalg.norm(vec)


def align(a, b):
    a, b = direction(a), direction(b)
    cross = np.cross(a, b)
    return (
        R.from_rotvec(
            direction(cross) * math.atan2(np.linalg.norm(cross), np.dot(a, b))
        ).as_matrix()
        if np.linalg.norm(cross) > 1e-8
        else eye
    )


def two_link(rot, start, target, bias):
    """Solve a limb in neutral hips space, biasing its bend toward the pole."""
    a, b, c = start, start + 1, start + 2
    d = target - p[a]
    n = direction(d)
    l1 = np.linalg.norm(p[b] - p[a])
    l2 = np.linalg.norm(p[c] - p[b])
    length = np.clip(np.linalg.norm(d), abs(l1 - l2) + 0.0001, l1 + l2 - 0.001)
    h = (length**2 + l1**2 - l2**2) / (2 * length)
    middle = n * h + direction(bias - n * np.dot(n, bias)) * math.sqrt(max(0, l1 * l1 - h * h))
    rot[a] = align(p[b] - p[a], middle)
    rot[b] = align(p[c] - p[b], n * length - middle)
    return n * length - middle


def linear(t, keys):
    return np.array([np.interp(t, list(keys), y) for y in zip(*keys.values())])


# Alternate heel strikes every 16 frames from frame 24 through 152.
def walk(t):
    step = 0.565
    vel = step / 16
    if t < 24:
        z = 0.5 * vel * max(t - 8, 0) ** 2 / 16
    elif t > 152:
        z = 8.5 * step + vel * (min(t - 152, 16) - min(t - 152, 16) ** 2 / 32)
    else:
        z = (0.5 + (t - 24) / 16) * step
    phase = (t - 24) * pi / 16
    weight = min(1, max(0, (t - 6) / 16), max(0, (170 - t) / 16))
    x = 0.026 * sin(phase) * weight
    y = 0.997 - weight * (0.018 + 0.016 * cos(2 * phase))
    root = A([x, y, z])
    targets = []
    for s in (1, -1):
        # Foot placements on a straight track. Endpoint offsets keyed in world space.
        contacts = {0: (s * 0.102, 0.079, -0.015), 8: (s * 0.102, 0.079, -0.015)}
        strides = list(range(24 if s == 1 else 40, 153, 32))
        for f in strides:
            i = 1 + (f - 24) // 16
            front = i * step - 0.015
            contacts[f] = (s * 0.095, 0.079, front)
            if f < 152:
                contacts[f + 16] = (s * 0.095, 0.079, front)
            if f + 32 <= 152:
                contacts[f + 23] = (s * 0.107, 0.191, front + 0.303)
                contacts[f + 27] = (s * 0.101, 0.123, front + 0.862)
        if s == 1:
            contacts[15] = (s * 0.108, 0.153, 0.168)
        else:
            contacts[24] = (s * 0.102, 0.079, -0.015)
            contacts[31] = (s * 0.112, 0.18, 0.285)
            contacts[35] = (s * 0.103, 0.127, 0.852)
            contacts[160] = (s * 0.11, 0.14, 8.35 * step)
        contacts[168] = (s * 0.102, 0.079, 9 * step - 0.015)
        contacts[176] = contacts[168]
        foot = linear(t, dict(sorted(contacts.items())))
        swing = -s * cos(phase - 0.11) * weight
        wrist = root + A(
            [
                s * (0.237 + 0.02 * abs(swing)),
                -0.082 + 0.108 * swing * swing + 0.036 * swing,
                0.033 + 0.238 * swing,
            ]
        )
        targets.append((foot, wrist, None))
    return root, targets


def standing(t, action):
    salute = action == "salute"
    x, y, z = linear(
        t,
        {
            0: (0, 1.005, 0),
            12: (0.01, 1, 0),
            20: (0.021, 1.006, 0.005),
            39: (0.009, 1.011, 0.012),
            54: (0.008, 1.01, 0.01),
            72: (-0.012, 0.999, -0.006),
            87: (0, 1.005, 0),
        }
        if salute
        else {
            0: (0, 1, 0),
            17: (0.018, 0.994, 0.005),
            38: (0.063, 0.996, -0.009),
            55: (0.044, 1, -0.005),
            72: (0.012, 1.003, 0.014),
            93: (-0.052, 0.995, 0.002),
            105: (-0.025, 0.997, -0.003),
            120: (0, 1, 0),
        },
    )
    root = A([x, y, z])
    targets = []
    for s in (1, -1):
        wrist = root + A(
            [
                s * 0.245 - x * 0.42,
                -0.104 + 0.009 * sin(t * 0.097 + s),
                0.033 + 0.025 * s * cos(t * 0.058),
            ]
        )
        orient = None
        if salute and s < 0:
            wrist = linear(
                t,
                {
                    0: (-0.241, 0.901, 0.02),
                    10: (-0.237, 0.89, 0.009),
                    16: (-0.271, 0.931, 0.136),
                    22: (-0.335, 1.15, 0.337),
                    27: (-0.307, 1.45, 0.322),
                    33: (-0.236, 1.601, 0.25),
                    41: (-0.235, 1.606, 0.246),
                    54: (-0.236, 1.604, 0.248),
                    59: (-0.251, 1.582, 0.253),
                    65: (-0.323, 1.402, 0.314),
                    71: (-0.31, 1.077, 0.291),
                    79: (-0.263, 0.89, 0.081),
                    87: (-0.241, 0.901, 0.02),
                },
            )
            if 27 <= t <= 65:
                orient = A([0.162, 0.058, -0.043])
        foot = A([s * 0.119, 0.079, 0.031 * s - 0.016])
        targets.append((foot, wrist, orient))
    return root, targets


def key(t, action):
    """Convert wrist and ankle targets to the 30-joint local rotations used by Kimodo."""
    root, targets = walk(t) if action == "walk" else standing(t, action)
    rot = np.tile(eye, (30, 1, 1))
    for s, (foot, wrist, orient), leg, arm in zip((1, -1), targets, (22, 26), (11, 17)):
        two_link(rot, leg, foot - root, A([0.06 * s, 0.0, 1.0]))
        rot[leg + 2] = R.from_rotvec([0.0, 0.04 * s, 0.0]).as_matrix()
        bias = A([s * 0.89, -0.64, 0.01]) if orient is not None else A([0.32 * s, -0.12, -1])
        forearm = two_link(rot, arm, wrist - root, bias)
        hand = orient if orient is not None else forearm
        rot[arm + 2] = align(A([s, 0.0, 0.0]), hand)
    local = np.stack(
        [rot[parent].T @ rot[i] if parent >= 0 else rot[i] for i, parent in enumerate(parents)]
    )
    return root.tolist(), R.from_matrix(local).as_rotvec().tolist()


def make(action):
    n = ns[action]
    if action == "walk":
        # Key the boot on stance, also the swing apex and heel approach.
        left = (
            [0, 7, 15]
            + [t + d for t in range(24, 153, 32) for d in [0, 8, 16, 23, 27] if t + d <= 152]
            + [160, 168, 176]
        )
        right = (
            [0, 8, 16, 24, 31, 35]
            + [t + d for t in range(40, 137, 32) for d in [0, 8, 16, 23, 27] if t + d <= 152]
            + [160, 168, 176]
        )
        arms = [0, 12] + list(range(24, 153, 16)) + [164, 176]
        rootids = list(range(0, n, 4))
    else:
        left = right = (
            [0, 12, 23, 33, 45, 56, 66, 79, 87]
            if action == "salute"
            else [0, 17, 29, 38, 47, 55, 72, 82, 93, 105, 120]
        )
        arms = [0, 16, 33, 54, 71, 87] if action == "salute" else [0, 17, 38, 55, 72, 93, 105, 120]
        rootids = left
    keyed = {i: key(i, action) for i in range(n)}

    def path(i):
        return [keyed[i][0][0], keyed[i][0][2]]

    ctrl = [
        dict(
            type="root2d",
            frame_indices=rootids,
            smooth_root_2d=[path(i) for i in rootids],
            global_root_heading=[[1.0, 0.0]] * len(rootids),
        )
    ]
    sal = [0, 10, 16, 22, 27, 33, 41, 54, 59, 65, 71, 79, 87]
    for name, times in [
        ("left-foot", left),
        ("right-foot", right),
        ("left-hand", arms),
        ("right-hand", sal if action == "salute" else arms),
    ]:
        ctrl.append(
            dict(
                type=name,
                frame_indices=times,
                root_positions=[keyed[i][0] for i in times],
                local_joints_rot=[keyed[i][1] for i in times],
                smooth_root_2d=[path(i) for i in times],
            )
        )
    if action != "walk":
        times = [0, n - 1]
        ctrl.append(
            dict(
                type="fullbody",
                frame_indices=times,
                root_positions=[keyed[i][0] for i in times],
                local_joints_rot=[keyed[i][1] for i in times],
                smooth_root_2d=[path(i) for i in times],
            )
        )
    file = Path(action + ".constraints.json")
    file.write_text(json.dumps(ctrl, separators=(",", ":"), allow_nan=False))
    return file


def empty(batch):
    """Empty tokens for constraint-only generation. No text model is loaded."""
    assert all(v == "" for v in batch)
    return torch.zeros((len(batch), 1, 4096)), [0 for _ in batch]


@torch.inference_mode()
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--prepare", action="store_true", help="Validate numeric constraints on CPU and exit."
    )
    args = parser.parse_args()
    bones = SOMASkeleton77().bone_index
    mapping = {k: bones[v] for k, v in outmap.items()}
    Path("joints.json").write_text(json.dumps(mapping, indent=2))
    files = {a: make(a) for a in ns}
    if args.prepare:
        for a in files:
            cs = load_constraints_lst(str(files[a]), sk)
            print(a, [(c.name, len(c.frame_indices)) for c in cs])
            for c in cs:
                assert all(0 <= i < ns[a] for i in c.frame_indices)
        return
    if not torch.cuda.is_available():
        parser.error("Generation needs CUDA. Use --prepare to check constraints on CPU.")
    print(torch.__version__, torch.cuda.get_device_name(0))
    model = kimodo.load_model(MODEL, device="cuda", text_encoder=empty)
    if model.fps != 30:
        raise ValueError(f"Expected 30 Hz for {MODEL}, got {model.fps}")
    for i, (action, n) in enumerate(ns.items()):
        seed = SEED + i
        torch.manual_seed(seed)
        cs = load_constraints_lst(str(files[action]), model.skeleton)
        result = model(
            "",
            num_frames=n,
            num_denoising_steps=STEPS,
            num_samples=SAMPLES,
            constraint_lst=cs,
            cfg_type="separated",
            cfg_weight=[0.0, 2.0],
            root_margin=0.012,
            post_processing=True,
            return_numpy=False,
        )
        joints = result["posed_joints"].cpu().numpy()
        if joints.shape != (SAMPLES, n, 77, 3) or not np.isfinite(joints).all():
            raise ValueError(
                f"Invalid {action} samples, expected {SAMPLES} takes of {n} frames with 77 finite XYZ landmarks"
            )
        np.savez_compressed(action + ".npz", joints=joints, seed=seed)
        for candidate, sequence in enumerate(joints):
            frames = [
                {joint: [round(float(x), 6) for x in frame[id]] for joint, id in mapping.items()}
                for frame in sequence
            ]
            Path(f"{action}-{candidate}.json").write_text(
                json.dumps(frames, allow_nan=False, separators=(",", ":"))
            )
        print(action, seed, joints.shape, flush=True)


if __name__ == "__main__":
    main()
