# SPDX-License-Identifier: MIT
"""Evaluate absolute authored contacts, report posture drift and continuity, export approved takes."""

import argparse
import hashlib
import json
import shutil
from pathlib import Path

import numpy as np

walk_keys = range(24, 153, 16)


def norm(x):
    return np.linalg.norm(x, axis=-1)


def n(name, seq):
    return seq[:, idx[name]]


def errors(seq, kind):
    hips = n("Hips", seq)
    head = n("Head", seq)
    feet = np.stack([n("Ankle.L", seq), n("Ankle.R", seq)], 1)
    toes = np.stack([n("Toe.L", seq), n("Toe.R", seq)], 1)
    wrists = np.stack([n("Wrist.L", seq), n("Wrist.R", seq)], 1)
    rt = n("Shoulder.R", seq)
    lt = n("Shoulder.L", seq)
    keyset = list(idx.values())
    jerk = norm(np.diff(seq[:, keyset], n=3, axis=0))
    tilt = norm((head - hips)[:, [0, 2]])
    trunk = lt - rt
    ang = np.degrees(np.arctan2(trunk[:, 2], trunk[:, 0]))
    info = dict(
        jerk95=np.percentile(jerk, 95),
        jerkMax=np.max(jerk),
        footYmin=np.min(feet[:, :, 1]),
        toeYmin=np.min(toes[:, :, 1]),
        lean95=np.percentile(tilt, 95),
        leanMax=np.max(tilt),
        turnMax=np.max(abs(ang)),
        sway=np.ptp(hips[:, 0]),
        hipYmin=np.min(hips[:, 1]),
        hipYmax=np.max(hips[:, 1]),
    )
    local = seq[:, keyset] - hips[:, None, :]
    if kind == "walk":
        contact = []
        peaks = []
        direction = []
        for i, k in enumerate(walk_keys[:-1]):
            side = i % 2
            stance = feet[k + 1 : k + 15, side]
            contact.append(np.max(norm(stance - stance.mean(axis=0))))
            peaks.append(feet[k : k + 16, 1 - side, 1].max())
            direction.append(wrists[k, 1 - side, 2] - wrists[k, side, 2])
        loops = {}
        for k in range(24, 121):
            dpos = norm(local[k] - local[k + 32])
            dvel = norm((local[k + 1] - local[k - 1]) - (local[k + 33] - local[k + 31])) / 2
            loops[k] = float(np.mean(dpos) + 0.35 * np.max(dpos) + np.mean(dvel) + np.max(dvel))
        info.update(
            driftMed=np.median(contact),
            driftMax=np.max(contact),
            legLiftMin=np.min(peaks),
            swingMin=np.min(direction),
            swingMean=np.mean(direction),
            travel=hips[-1, 2] - hips[0, 2],
            cycleBest=min(loops, key=loops.get),
            cycleScore=min(loops.values()),
            cycleMedian=np.median(list(loops.values())),
            zBacksteps=np.sum(np.diff(hips[24:153, 2]) < 0),
        )
    else:
        info.update(
            footDriftMax=norm(feet - feet.mean(axis=0, keepdims=True)).max(),
            toeDriftMax=norm(toes - toes.mean(axis=0, keepdims=True)).max(),
            wristDriftLeftMax=norm(wrists[:, 0] - wrists[0, 0]).max(),
            lastMax=norm(local[0] - local[-1]).max(),
        )
        if kind == "salute":
            span = slice(33, 55)
            limb = wrists[span, 1] - head[span]
            # SOMA 77 landmark 56 is the tip of the right middle finger.
            tip = seq[span, 56] - head[span]
            elbow = n("Elbow.R", seq)[span]
            info.update(
                wristX=limb[:, 0].mean(),
                wristY=limb[:, 1].mean(),
                wristZ=limb[:, 2].mean(),
                targetError=norm(limb - [-0.228, 0.002, 0.137]).mean(),
                holdDrift=norm(limb - limb.mean(axis=0)).max(),
                tipX=tip[:, 0].mean(),
                tipY=tip[:, 1].mean(),
                tipZ=tip[:, 2].mean(),
                elbowX=elbow[:, 0].mean(),
                elbowY=elbow[:, 1].mean(),
                returnError=norm(wrists[-1, 1] - wrists[0, 1]),
                maxReach=wrists[:, 1, 1].max(),
            )
    return {k: round(float(v), 5) for k, v in info.items()}


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument(
    "choices",
    metavar="INDEX",
    type=int,
    nargs="*",
    help="Optional zero-based indices for walk, salute and idle.",
)
args = parser.parse_args()
if len(args.choices) not in (0, 3) or any(i not in range(6) for i in args.choices):
    parser.error("Provide three indices in 0..5 or omit all three to compare without selecting.")
for name in ("joints.json", "walk.npz", "salute.npz", "idle.npz"):
    if not Path(name).is_file():
        parser.error(f"Missing {name}. Run generate.py in this directory first.")
idx = json.loads(Path("joints.json").read_text())
for j, kind in enumerate(("walk", "salute", "idle")):
    f = Path(kind + ".npz")
    with np.load(f) as dat:
        summary = [errors(sample, kind) for sample in dat["joints"]]
        seed = int(dat["seed"])
    Path(kind + ".stats.json").write_text(json.dumps(summary, indent=2))
    print(kind)
    keys = list(summary[0])
    print("               ", "  ".join(str(i).rjust(8) for i in range(len(summary))))
    for k in keys:
        print(k.rjust(15), "  ".join(str(x[k]).rjust(8) for x in summary))
    if args.choices:
        selected = args.choices[j]
        seq = f"{kind}-{selected}.json"
        if not Path(seq).is_file():
            parser.error(f"Missing {seq}. Run generate.py in this directory first.")
        shutil.copyfile(seq, f"{kind}.json")
        print("selected", selected, "seed", seed, sha(seq))
