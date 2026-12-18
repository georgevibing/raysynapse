"""Mix the 540-frame camera edit from the four shipped CC0 loops."""
from argparse import ArgumentParser
from hashlib import sha256
import json
from pathlib import Path
from subprocess import CalledProcessError

import numpy as np
from scipy import signal

from master import RATE, ROOT, db, decode, measure, run, tame, width

SAMPLES = 540 * (RATE // 30)
TIME = np.arange(SAMPLES) / RATE
TARGET = -16.
HASHES = json.loads((ROOT / "sources.json").read_text(encoding="utf-8"))["outputs"]


def curve(*points):
    seconds, values = zip(*points)
    return np.interp(TIME, seconds, values)[:, None]


def source(name, start=None):
    path = ROOT / (name + ".mp3")
    if sha256(path.read_bytes()).hexdigest() != HASHES[path.name]:
        raise ValueError(f"Restore {path.name} from this revision before mixing")
    samples = decode(path)
    if start is not None:
        first = round(start * RATE)
        samples = samples[first:first+SAMPLES]
        if len(samples) != SAMPLES:
            raise ValueError(f"Short track {path.name}")
    return samples.astype(np.float64)


def fire():
    # Keep the metallic knocks at 2.7, 14.4, 15.9 and 24.4 s out of the edit.
    # Equal power overlaps at shot changes preserve the level of unrelated pops.
    original = source("fire")
    result = np.zeros((SAMPLES, 2))
    for origin, at, until, fade_in, fade_out in [
        (3.625, 0., 9.875, 0., .475),
        (16.65, 9.4, 15.95, .475, .45),
        (25.25, 15.5, 18., .45, 0.),
    ]:
        first, end, pos = (round(t*RATE) for t in (at, until, origin))
        block = original[pos:pos+end-first].copy()
        for seconds, view in [(fade_in, block), (fade_out, block[::-1])]:
            count = round(seconds*RATE)
            view[:count] *= np.sin(np.linspace(0., np.pi/2, count))[:, None]
        result[first:end] += block
    return result


def mix():
    # Pull in the fast, bright detail as the camera gets close to the wood.
    near = curve((0., .3), (4.9, .47), (5.31, 1.), (9.6, 1.), (9.94, .72),
                 (12.2, .8), (15.27, .61), (16.8, .25), (18., .08))
    body = width(fire(), 1.26)
    presence = signal.butter(1, [820, 3900], fs=RATE, output="sos", btype="bandpass")
    body += .36*signal.sosfilt(presence, body, axis=0)
    dark = signal.sosfilt(signal.butter(2, 4100, fs=RATE, output="sos"), body, axis=0)
    body = dark + near*(body-dark)
    # Keep one hard snap from masking the transition back to the full bowl.
    body *= db(-4.*np.exp(-((TIME-9.63)/.09)**2))[:, None]
    body *= db(curve((0., -7.5), (4.92, -5.), (5.32, .5), (9.52, -1.), (10., -3.),
                     (12.2, -2.), (12.9, -3.), (13.38, -2.5), (15.3, -2.), (15.6, -3.2),
                     (16.4, -10.), (17.7, -25.)))
    pops = source("embers", .17)
    pops = signal.sosfilt(signal.butter(2, 9600, fs=RATE, output="sos"), pops, axis=0)
    pops *= db(curve((0., -14.), (5., -11.), (5.3, -5.5), (6.2, -7.), (9.5, -7.5), (9.92, -9.),
                     (12., -9.), (14., -8.), (15.5, -6.5), (16.52, -5.25), (18., -13.)))

    # Let the air pass across the frame and back.
    air = source("wind", 2.8)
    air *= db(curve((0., -13.), (2.8, -17.), (4.8, -16.), (5.3, -23.),
                    (9.5, -22.), (11.4, -14.), (12.2, -4.5), (12.75, -15.),
                    (13.31, -14.), (14.3, -14.), (15.55, -16.), (17.55, -15.)))
    # A shorter second gust follows the reversal without repeating the first.
    air += source("wind", 6.56) * curve((12.63, 0.), (13.26, .55), (13.62, .31), (14.2, 0.))
    pan = curve((10.62, 0.), (11.9, -.76), (12.55, .77), (13.02, .63), (13.57, -.68), (14.76, 0.))
    air *= np.sqrt(1 + pan*np.array([-1., 1.]))

    # Center the bass accents at 5.25 and 15.30 s. Leave room for the gust.
    score = source("score", 5.53)
    bass = signal.sosfilt(signal.butter(2, 135, fs=RATE, output="sos"), score, axis=0)
    score += width(bass, .36) - bass
    score *= db(curve((0., .2), (3.5, .15), (5.25, -.4), (5.7, -6.), (9.25, -6.),
                      (10.4, -.7), (12.23, -4.), (13.38, -3.), (15.3, .35), (18., -2.)))
    fade = curve((0., 0.), (.17, 1.), (17.4, 1.), (TIME[-1], 0.))
    return (body + pops + air + score) * np.sin(.5*np.pi*fade)**2


def verify(file):
    """Read the whole first audio stream and check the delivered mix."""
    probe = run("ffprobe", "-v", "error", "-select_streams", "a:0", "-show_streams",
                "-of", "json", file)
    streams = json.loads(probe.stdout)["streams"]
    if not streams:
        raise ValueError(f"No audio track in {file}")
    info = streams[0]
    aac = info["codec_name"] == "aac" and info.get("profile") == "LC"
    if not aac and info["codec_name"] != "pcm_s24le":
        raise ValueError(f"Expected AAC-LC or 24-bit PCM in {file}")
    if info["channels"] != 2 or int(info["sample_rate"]) != RATE:
        raise ValueError(f"Expected 48 kHz stereo in {file}")
    if info.get("duration_ts") != SAMPLES or info["time_base"] != f"1/{RATE}" or info.get("start_pts", 0):
        raise ValueError(f"Expected 18 seconds starting at zero in {file}")
    raw = run("ffmpeg", "-v", "error", "-xerror", "-i", file, "-map", "0:a:0",
              "-f", "f32le", "-").stdout
    samples = np.frombuffer(raw, "<f4").reshape(-1, 2)
    # AAC packets contain 1024 samples. The last packet may include silence
    # after the 864,000 samples in the edit list, depending on the decoder.
    padding = len(samples) - SAMPLES
    allowed = (-SAMPLES) % 1024 if aac else 0
    if not 0 <= padding <= allowed or not np.isfinite(samples).all():
        raise ValueError(f"Check decoded length or samples in {file}")
    if padding and abs(samples[SAMPLES:]).max() > .0001:
        raise ValueError(f"Check AAC padding in {file}")
    samples = samples[:SAMPLES]
    loudness, peak = measure(samples)
    print(f"{file.name}  {len(samples)} samples  {loudness:.1f} LUFS  {peak:.1f} dBTP")
    if not TARGET - .3 <= loudness <= TARGET + .3 or peak > -2.:
        raise ValueError(f"Check loudness and peaks of {file}")
    if abs(samples[[0, -1]]).max() > .001:
        raise ValueError(f"Check fades in {file}")
    mono = samples.mean(axis=1, keepdims=True)
    folded = measure(np.repeat(mono, 2, axis=1))[0]
    print(f"Stereo to mono  {folded-loudness:+.1f} LU")
    if folded < loudness - 2.:
        raise ValueError(f"Check stereo cancellation in {file}")


def render(out):
    wav = out / "mix.wav"
    aac = out / "mix.m4a"
    if wav.exists() or aac.exists():
        raise FileExistsError("Choose a fresh folder for this mix")
    out.mkdir(parents=True, exist_ok=True)
    stereo = mix()
    stereo *= db(TARGET - measure(stereo)[0])
    # A crackle can peak between two samples. Limit both channels with one
    # look-ahead envelope from 4× peak detection. Keep the 48 kHz waveform.
    up = signal.resample_poly(stereo, 4, 1, axis=0)
    peaks = np.maximum(1e-9, np.abs(up).reshape(SAMPLES, 4, 2).max(axis=1))
    stereo *= tame(peaks, -2.7, 1.) / peaks
    run("ffmpeg", "-n", "-v", "error", "-f", "f32le", "-ar", str(RATE), "-ac", "2",
        "-i", "-", "-c:a", "pcm_s24le", wav, raw=stereo.astype("<f4").tobytes())
    run("ffmpeg", "-n", "-v", "error", "-i", wav, "-c:a", "aac", "-b:a", "256k",
        "-movflags", "+faststart", aac)
    verify(wav)
    verify(aac)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check the first audio track in a file")
    parser.add_argument("path", type=Path, help="new mix folder, or a WAV, M4A or MP4 with --check")
    args = parser.parse_args()
    try:
        if args.check:
            verify(args.path)
        else:
            render(args.path)
    except CalledProcessError as error:
        parser.error(error.stderr.decode(errors="replace").strip())
    except (OSError, ValueError) as error:
        parser.error(str(error))
