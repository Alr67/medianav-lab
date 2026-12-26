#!/bin/sh
# SPDX-License-Identifier: MIT
# Build the board inside a private extraction of the upstream release.
set -eu
if [ "$#" -ne 1 ]; then
    echo "usage: rom/build-qemu.sh /path/to/qemu-11.1.4.tar.xz" >&2
    exit 1
fi
expected=2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458
archive=$(realpath "$1")
cd "$(dirname "$0")/.."
actual=$(sha256sum < "$archive")
if [ "${actual%% *}" != "$expected" ]; then
    echo "unexpected archive digest, expected QEMU 11.1.4 tar.xz" >&2
    exit 1
fi
src=build/qemu-11.1.4
mkdir -p build/qemu
if [ ! -f "$src/.medianav" ]; then
    if [ -e "$src" ]; then
        echo "unrecognized source directory $src" >&2
        exit 1
    fi
    tmp=$(mktemp -d build/qemu-src.XXXXXXXX)
    trap 'rm -rf "$tmp"' EXIT
    tar -xf "$archive" --strip-components=1 -C "$tmp"
    for file in medianav.c display.c display.h touch.c touch.h storage.c storage.h dma.c dma.h; do
        ln -s "$PWD/rom/$file" "$tmp/hw/mips/$file"
    done
    ln -s "$PWD/rom/au13xx.inc" "$tmp/target/mips/au13xx.inc"
    sed -i "/^hw_arch +=/i mips_ss.add(files('medianav.c', 'display.c', 'touch.c', 'storage.c', 'dma.c'))" "$tmp/hw/mips/meson.build"
    sed -i '/^const mips_def_t mips_defs\[\] =$/ { n; a #include "au13xx.inc"
    }' "$tmp/target/mips/cpu-defs.c.inc"
    touch "$tmp/.medianav"
    mv -T "$tmp" "$src"
    trap - EXIT
fi
# Register new peripherals in both fresh and previously configured trees.
for file in usb-lab-aoa.c uart.c uart.h gps.c; do
    if [ ! -e "$src/hw/mips/$file" ]; then
        ln -s "$PWD/rom/$file" "$src/hw/mips/$file"
    fi
    if [ "${file##*.}" = c ] && ! grep -Fq "mips_ss.add(files('$file'))" "$src/hw/mips/meson.build"; then
        sed -i "/^hw_arch +=/i mips_ss.add(files('$file'))" "$src/hw/mips/meson.build"
    fi
done
printf '%s\n' CONFIG_USB_EHCI_SYSBUS=y CONFIG_USB_OHCI_SYSBUS=y CONFIG_SD=y CONFIG_SERIAL=y \
    CONFIG_GENERIC_LOADER=y CONFIG_USB_STORAGE_CLASSIC=y > "$src/configs/devices/mipsel-softmmu/medianav.mak"
sdl=--disable-sdl
if pkg-config --exists sdl2; then
    sdl=--enable-sdl
fi
cd build/qemu
../qemu-11.1.4/configure --python="${PYTHON:-python3}" --target-list=mipsel-softmmu \
    --without-default-features --without-default-devices --with-devices-mipsel=medianav \
    "$sdl" --enable-tcg --enable-pixman --disable-download --disable-docs --disable-tools
ninja -j "${JOBS:-4}" qemu-system-mipsel
