#!/bin/sh
# SPDX-License-Identifier: MIT
# Rebuilds speaker.glb in about 7 minutes. The scene uses the committed file, so its build does not run this script.
#
#   examples/first-words/author/make.sh DOWNLOADS WORK [shapes]
#
# DOWNLOADS contains the files listed in ../sources.json, in the folders given there. WORK is a folder for intermediate
# files. "shapes" keeps the textures of the last run. BLENDER is the path of Blender 5.1, and PYTHON of a Python with
# numpy, scipy and Pillow.
set -e
[ $# -ge 2 ] || { echo "Usage: make.sh DOWNLOADS WORK [shapes]"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$2"
"${BLENDER:-blender}" -b --factory-startup -t 4 -P "$here/body.py" -- "$1" "$2" $3
"${PYTHON:-python3}" "$here/eyes.py" "$2" $3
"${PYTHON:-python3}" "$here/motion.py" "$1" "$2"
node "$here/pack.mjs" "$2" "$here/../speaker.glb" "$2/plain.glb"
