#!/bin/sh
# Build and run the permanent launcher host tests.
# Usage: permanent_host.sh [firmware-checkout]   (needs a C compiler and libcrypto headers)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
firmware=${1:-$here/../../../medianav-firmware}
work=$(mktemp -d "${TMPDIR:-/tmp}/permanent-host.XXXXXX")
trap 'rm -rf "$work"' EXIT
set -- -std=c11 -O2 -g -Wall -Wextra -Werror -Wno-deprecated-declarations -fshort-wchar \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$here/permanent_host" -I"$here/wince" -I"$firmware/platform/wince"
${CC:-cc} "$@" "$here/permanent_boot.c" -o "$work/permanent-boot"
ASAN_OPTIONS=${ASAN_OPTIONS-detect_leaks=0} "$work/permanent-boot"
${CC:-cc} "$@" "$here/permanent_host.c" -lcrypto -o "$work/permanent-host"
# The harness keeps its images until exit, so leak detection stays off.
ASAN_OPTIONS=${ASAN_OPTIONS-detect_leaks=0} "$work/permanent-host"
