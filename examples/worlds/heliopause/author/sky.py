# SPDX-License-Identifier: MIT
# Makes the two maps of the sky from the painted pictures. sky_front has the clouds around the sun,
# where the route looks. sky_rest fills the other sides.
#   python sky.py clouds.webp clouds-rest.webp maps
import sys

from PIL import Image, ImageFilter

front, rest, out = sys.argv[1:4]
for source, name, wide in ((front, "sky_front", 2048), (rest, "sky_rest", 1024)):
    picture = Image.open(source).convert("RGB").resize((wide, wide // 2), Image.LANCZOS)
    picture.filter(ImageFilter.UnsharpMask(1.6, 60, 0)).save(f"{out}/{name}.webp", quality=90, method=6)
