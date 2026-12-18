"""Rebuild only the audio from locally registered sources. See README.md."""
from argparse import ArgumentParser
from hashlib import sha256
from pathlib import Path
import json
import re
import subprocess
import numpy as np
from scipy import signal, ndimage

RATE = 48000
ROOT = Path(__file__).resolve().parent
SOURCES = json.loads((ROOT / "sources.json").read_text(encoding="utf-8"))["sources"]


def run(*args, raw=None):
    return subprocess.run(args, input=raw, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, check=True)


def decode(file):
    raw = run("ffmpeg", "-v", "error", "-i", file, "-ac", "2", "-ar", str(RATE),
              "-f", "f32le", "-").stdout
    return np.frombuffer(raw, "<f4").reshape(-1, 2)


def recording(folder, name, start, duration):
    meta = next(row for row in SOURCES if row["file"] == name)
    source = folder / name
    if sha256(source.read_bytes()).hexdigest() != meta["sha256"]:
        raise ValueError(f"{name} differs from the registered recording")
    block = decode(source)[round(start*RATE):round((start+duration)*RATE)]
    if len(block) != round(duration*RATE):
        raise ValueError(f"Short source {name}")
    return block


def band(x, lo, hi):
    return signal.sosfilt(signal.butter(2, [lo, hi], btype="bandpass",
                                       fs=RATE, output="sos"), x, axis=0)


def width(x, amount):
    centre = x.mean(axis=1, keepdims=True)
    return centre + amount * (x-centre)


def db(x):
    return 10 ** (x/20)


def loop(x, seconds):
    # The tail dissolves into the head. Cut at a continuous point in the
    # original recording, so both sides of the actual wrap are adjacent.
    count = seconds * RATE
    fade = len(x) - count
    if not 0 < fade < count:
        raise ValueError("Provide one loop plus overlap")
    theta = np.linspace(0, np.pi/2, fade)[:, None]
    join = x[count:]*np.cos(theta) + x[:fade]*np.sin(theta)
    return np.concatenate([x[fade:count], join])


def tame(x, threshold, ratio):
    # Linked look-ahead on the loudest individual snaps, in 1 ms blocks.
    window = RATE // 1000
    peak = np.max(abs(x).reshape(-1, window*2), axis=1)
    peak = ndimage.maximum_filter1d(peak, size=17)
    trim = np.minimum(1., db(threshold)/np.maximum(peak, 1.e-9)) ** ratio
    recovery = trim.copy()
    for i in range(1, len(trim)):
        recovery[i] = min(trim[i], recovery[i-1]+.016)
    curve = ndimage.gaussian_filter1d(recovery, sigma=2.)
    return x * np.interp(np.arange(len(x))/window, np.arange(len(curve)), curve)[:, None]


def measure(x):
    log = run("ffmpeg", "-hide_banner", "-f", "f32le", "-ar", str(RATE), "-ac", "2",
              "-i", "-", "-af", "ebur128=peak=true", "-f", "null", "-",
              raw=x.astype("<f4").tobytes()).stderr.decode(errors="replace").split("Summary:")[-1]
    return tuple(float(re.search(field + r":\s+([-\d.]+)", log)[1]) for field in ("I", "Peak"))


def master(output, name, x, target, bitrate):
    x *= db(target - measure(x)[0])
    x = tame(x, -6.2, 1.)
    out = output / (name + ".mp3")
    run("ffmpeg", "-y", "-v", "error", "-f", "f32le", "-ar", str(RATE), "-ac", "2",
        "-i", "-", "-codec:a", "libmp3lame", "-b:a", bitrate, "-write_xing", "1",
        "-map_metadata", "-1", out, raw=x.astype("<f4").tobytes())
    result = decode(out)
    loud, peak = measure(result)
    if len(result) != len(x) or not np.isfinite(result).all() or peak > -3.0:
        raise ValueError(f"Check the decoded samples of {name}")
    print(f"{name}   {len(x)/RATE:g}s   {loud:.1f} LUFS   {peak:.1f} dBTP")


def tracks(src, dest):
    # Start on a relatively sparse passage. Leave room for transients.
    fire = band(recording(src, "hearth.wav", 9.5, 35), 62, 15500)
    fire = tame(width(fire, .52), -28, .71)
    fire = loop(fire, 32)
    # Pull back the double wooden knock under the first camera move.
    t = np.arange(len(fire))/RATE
    fire *= db(-7*np.exp(-((t-2.50)/.092)**2) - 4.5*np.exp(-((t-2.71)/.07)**2))[:, None]
    master(dest, "fire", fire, -18, "160k")
    ticks = band(recording(src, "open.wav", 9, 25), 430, 16500)
    master(dest, "embers", loop(tame(width(ticks, .58), -34, .6), 23), -21, "128k")
    grass = band(recording(src, "grass.wav", 30, 33), 90, 3650)
    master(dest, "wind", loop(grass, 29), -21, "128k")

    # Raise the drone one semitone to centre its low partial near 55 Hz
    # under the guitar's A. The score breathes before the motif returns.
    low = recording(src, "beams.mp3", 23, 64)
    low = signal.resample_poly(low, 755, 800, axis=0)
    bed = loop(width(band(low, 34, 4000), .54), 52)
    motif = band(recording(src, "guitar.mp3", 1.6, 32), 110, 12500)
    t = np.arange(len(motif))/RATE
    envelope = np.sin(np.clip(np.minimum(t/5, (32-t)/8), 0, 1)*np.pi/2)**2
    pos = (np.arange(len(motif))-5*RATE) % len(bed)
    bed *= db(-20 - measure(bed)[0])
    bed[pos] += motif * envelope[:, None] * db(-28 - measure(motif)[0])
    master(dest, "score", bed, -19, "192k")


def recording_mix(tracks_dir, cues, output):
    levels = np.loadtxt(cues, delimiter=",")
    if levels.shape != (720, 6) or not np.isfinite(levels).all():
        raise ValueError("Expected 720 stereo mix decisions from sound-tests --cues")
    tick = RATE // 60
    total = tick * len(levels)
    index = np.arange(total)
    def ramp(x):
        return np.interp(index / tick, np.arange(len(x)), x)
    mix = np.zeros((total, 2))
    pan = ramp(levels[:, 4])
    for i, name in enumerate(("fire", "embers", "wind", "score")):
        x = decode(tracks_dir / (name + ".mp3"))[:total].astype(np.float64)
        if i < 2:
            x[:, 0] *= 1. - pan.clip(0, 1)
            x[:, 1] *= 1. + pan.clip(-1, 0)
            state = np.zeros((1, 2, 2))
            for j, cutoff in enumerate(levels[:, 5]):
                sos = signal.butter(2, cutoff, fs=RATE, output="sos")
                part = slice(j*tick, (j+1)*tick)
                x[part], state = signal.sosfilt(sos, x[part], axis=0, zi=state)
        mix += x * ramp(levels[:, i])[:, None]
    # The clip has fixed ends. The player runs indefinitely.
    mix *= np.sin(np.minimum(1., np.minimum(index / (.08*RATE),
                                             (total-index-1) / (.63*RATE))) * np.pi/2)[:, None]
    print("Scene before mastering", measure(mix))
    mix = tame(mix * db(-18 - measure(mix)[0]), -2.25, 1.)
    run("ffmpeg", "-y", "-v", "error", "-f", "f32le", "-ar", str(RATE), "-ac", "2",
        "-i", "-", "-codec:a", "pcm_s24le", output, raw=mix.astype("<f4").tobytes())
    print("Recording master", measure(mix))


if __name__ == "__main__":
    parser = ArgumentParser()
    parser.add_argument("--sources", type=Path, help="directory with the registered originals")
    parser.add_argument("--tracks", type=Path, required=True, help="output or previously built MP3 folder")
    parser.add_argument("--cues", type=Path, help="CSV written by sound-tests --cues")
    parser.add_argument("--wave", type=Path, help="destination WAV file for the recording")
    args = parser.parse_args()
    if bool(args.cues) != bool(args.wave) or not (args.sources or args.cues):
        parser.error("Pass --sources to master the loops or --cues and --wave for the recording.")
    if args.sources:
        args.tracks.mkdir(parents=True, exist_ok=True)
        tracks(args.sources, args.tracks)
    if args.cues:
        recording_mix(args.tracks, args.cues, args.wave)
