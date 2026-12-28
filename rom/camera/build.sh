#!/bin/sh
# SPDX-License-Identifier: MIT
# Link the camera model into a private copy of QEMU using SIM's existing objects, then check it.
set -eu
if [ "$#" -ne 2 ]; then
    echo "usage: rom/camera/build.sh /path/to/sim /path/to/output" >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
sim=$(realpath "$1")
mkdir -p "$2"
scratch=$(realpath "$2")
case $scratch/ in
    "$sim"/*) echo "rom/camera/build.sh: the output must be outside SIM" >&2; exit 2 ;;
esac
cp "$sim/rom/medianav.c" "$sim/rom/display.c" "$scratch/"
patch --batch -d "$scratch" -p2 < "$here/camera.patch"
. "$sim/env.sh"
cd "$sim/build/qemu"
python3 - "$scratch" "$sim" <<'PY'
import json
from pathlib import Path
import shlex
import subprocess
import sys

scratch, sim = map(Path, sys.argv[1:])
lines = subprocess.check_output(['ninja', '-t', 'commands', 'qemu-system-mipsel'], text=True).splitlines()
db = json.loads(subprocess.check_output(['ninja', '-t', 'compdb', '-x']))
link = shlex.split(next(entry['command'] for entry in db if entry['output'] == 'qemu-system-mipsel'))
assert '&&' not in link
for unit in ('medianav', 'display'):
    cc = shlex.split(next(line for line in lines if line.rstrip("'").endswith(f'hw/mips/{unit}.c')))
    old_obj = cc[cc.index('-o') + 1]
    obj = str(scratch / f'{unit}.o')
    cc[cc.index('-o') + 1] = obj
    cc[cc.index('-MF') + 1] = str(scratch / f'{unit}.d')
    cc[-1] = str(scratch / f'{unit}.c')
    cc[1:1] = ['-I' + str(sim / 'rom')]
    subprocess.run(cc, check=True)
    assert link.count(old_obj) == 1
    link[link.index(old_obj)] = obj
link[link.index('-o') + 1] = str(scratch / 'qemu-system-mipsel')
subprocess.run(link, check=True)
PY
python3 -B "$here/check.py" "$scratch/qemu-system-mipsel"
