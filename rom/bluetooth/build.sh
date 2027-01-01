#!/bin/sh
# SPDX-License-Identifier: MIT
# Test the BCSP fixture, then link it into a private copy of QEMU using SIM's existing objects.
set -eu
usage='usage: rom/bluetooth/build.sh /path/to/sim /path/to/output [passive|peer|camera|camera-peer]'
if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "$usage" >&2
    exit 2
fi
mode=${3:-passive}
case $mode in
    passive|peer|camera|camera-peer) ;;
    *) echo "$usage" >&2; exit 2 ;;
esac
here=$(cd "$(dirname "$0")" && pwd)
sim=$(realpath "$1")
mkdir -p "$2"
scratch=$(realpath "$2")
sh "$here/test.sh"
cp "$sim/rom/medianav.c" "$sim/rom/dma.c" "$scratch/"
if [ "$mode" = camera ] || [ "$mode" = camera-peer ]; then
    cp "$sim/rom/display.c" "$scratch/"
    patch --batch -d "$scratch" -p2 < "$here/../camera/camera.patch"
fi
patch --batch -d "$scratch" -p1 < "$here/uart0.patch"
patch --batch -d "$scratch" -p1 < "$here/dma-tx.patch"
if [ "$mode" = peer ] || [ "$mode" = camera-peer ]; then
    patch --batch -d "$scratch" -p1 < "$here/peer-medianav.patch"
    patch --batch -d "$scratch" -p1 < "$here/peer-dma.patch"
fi
. "$sim/env.sh"
cd "$sim/build/qemu"
python3 - "$scratch" "$sim" "$here" "$mode" <<'PY'
import json
from pathlib import Path
import shlex
import subprocess
import sys

scratch, sim, here = map(Path, sys.argv[1:4])
board = scratch / 'medianav.c'
dma = scratch / 'dma.c'
text = board.read_text()
anchor = '        if (addr >= UART && addr < UART + 0x1000 &&\n            medianav_uart_write'
assert text.count(anchor) == 1
text = text.replace('#include "uart.h"', '#include "uart.h"\n#include "trace.h"')
text = text.replace(anchor, '''        if (addr == UART + 4) {
            uint32_t enabled, modem;
            medianav_uart_read(s->uart0, 0x100, &enabled);
            medianav_uart_read(s->uart0, 0x18, &modem);
            if (enabled == 3 && !(modem & 0x10)) {
                uint8_t byte = value;
                controller_tx(&byte, 1);
            }
        }
''' + anchor)
board.write_text(text)
text = dma.read_text()
anchor = '        /* shortcut: untimed TX to the null sink; model the FIFO before attaching a peer. */'
assert text.count(anchor) == 1
text = '#include "trace.h"\n#include "sco.h"\n' + text.replace(anchor, '        controller_tx(s->ram + source, length);\n' + anchor)
dma.write_text(text)
lines = subprocess.check_output(['ninja', '-t', 'commands', 'qemu-system-mipsel'], text=True).splitlines()
objects = {}
extra = ("trace", "hci", "phone", "hf", "media", "sco")
display = ("display",) if sys.argv[4] in ("camera", "camera-peer") else ()
for unit in ("medianav", "dma", *display, *extra):
    base = 'dma' if unit in extra else unit
    cc = shlex.split(next(line for line in lines if line.rstrip("'").endswith(f'hw/mips/{base}.c')))
    old_obj = cc[cc.index('-o') + 1]
    obj = str(scratch / f'{unit}.o')
    cc[cc.index('-o') + 1] = obj
    cc[cc.index('-MF') + 1] = str(scratch / f'{unit}.d')
    cc[-1] = str((here if unit in extra else scratch) / f'{unit}.c')
    cc[1:1] = ['-I' + str(sim / 'rom'), '-I' + str(here)]
    subprocess.run(cc, check=True)
    objects.setdefault(old_obj, []).append(obj)
db = json.loads(subprocess.check_output(['ninja', '-t', 'compdb', '-x']))
link = shlex.split(next(entry['command'] for entry in db if entry['output'] == 'qemu-system-mipsel'))
assert '&&' not in link
for old_obj, new in objects.items():
    assert link.count(old_obj) == 1
    i = link.index(old_obj)
    link[i:i + 1] = new
link[link.index('-o') + 1] = str(scratch / 'qemu-system-mipsel')
subprocess.run(link, check=True)
PY
