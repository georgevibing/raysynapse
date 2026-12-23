"""Make the pictures in ../textures again from the addresses in ../sources.json.

python pictures.py WORK [mountains|sky|surfaces|conifers ...]

Downloads go to WORK/sources and are checked against the hashes. The pictures go to WORK/textures.
Needs NumPy, Pillow and Blender 5.1, named by the variable BLENDER. Travertine, verdigris and plaster
come from generated pictures without an address, so their files are not made here."""
import hashlib
import json
import os
import subprocess
import sys
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent


def fetch(path, address, digest):
    kept = path.exists()
    if kept:
        data = path.read_bytes()
    else:
        request = urllib.request.Request(address, headers={'User-Agent': 'asset-fetch'})
        with urllib.request.urlopen(request, timeout=120) as answer:
            data = answer.read()
    found = hashlib.sha256(data).hexdigest()
    if found != digest:
        raise SystemExit(f'{path if kept else address} is not the listed file: expected {digest}, found {found}')
    if not kept:
        path.write_bytes(data)
    return path


def blender(script, *args):
    subprocess.run([os.environ.get('BLENDER', 'blender'), '-b', '--factory-startup', '-t', '6', '--python-exit-code', '1',
                    '-P', str(HERE / script), '--', *map(str, args)], check=True)


def heights(folder, elevation):
    """One height in metres for each pixel of the elevation tiles, north at the top."""
    places = {name: tuple(map(int, name.split('/'))) for name in elevation['sha256']}
    west, north = (min(p[k] for p in places.values()) for k in (0, 1))
    wide, high = (max(p[k] for p in places.values()) - low + 1 for k, low in ((0, west), (1, north)))
    with ThreadPoolExecutor(6) as pool:
        files = dict(zip(places, pool.map(lambda name: fetch(
            folder / f"{name.replace('/', '_')}.png", elevation['source'].format(x=places[name][0], y=places[name][1]),
            elevation['sha256'][name]), places)))
    land = np.zeros((high * 256, wide * 256), np.float32)
    for name, (x, y) in places.items():
        c = np.asarray(Image.open(files[name]).convert('RGB')).astype(np.float32)
        land[(y - north) * 256:(y - north + 1) * 256, (x - west) * 256:(x - west + 1) * 256] = \
            c[..., 0] * 256 + c[..., 1] + c[..., 2] / 256 - 32768
    return land


def main(work, *steps):
    import sky
    import surfaces
    steps = steps or ('mountains', 'sky', 'surfaces', 'conifers')
    work = Path(work).resolve()
    source, out = work / 'sources', work / 'textures'
    for folder in (source, out):
        folder.mkdir(parents=True, exist_ok=True)
    listed = json.loads((HERE.parent / 'sources.json').read_text(encoding='utf8'))
    panorama = work / 'mountains.npy'
    if 'mountains' in steps:
        np.save(work / 'heights.npy', heights(source, listed['backdrop']['elevation']))
        blender('mountains.py', work / 'heights.npy', panorama)
    if 'sky' in steps:
        clouds = listed['backdrop']['clouds']
        sky.make(np.load(panorama), fetch(source / 'clouds.hdr', clouds['source'], clouds['sha256']), out)
    if 'surfaces' in steps:
        scans = {}
        for scan in listed['scans']:
            for d in scan['downloads']:
                name = d['source'].rsplit('/', 1)[1]
                scans[name] = fetch(source / name, d['source'], d['sha256'])
        surfaces.scanned(scans, out)
        surfaces.brass(out)
        surfaces.plants(out)
    if 'conifers' in steps:
        blender('conifers.py', out / 'branch-colour.png', work)
        surfaces.conifers(np.load(work / 'conifer-colour.npy'), np.load(work / 'conifer-normal.npy'), out)
    print('Pictures in', out)


if __name__ == '__main__':
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    main(*sys.argv[1:])
