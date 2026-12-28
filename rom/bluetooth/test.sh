#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
cd "$(dirname "$0")"
dir=$(mktemp -d "${TMPDIR:-/tmp}/bt.XXXXXX")
trap 'rm -f "$dir/check"; rmdir "$dir"' EXIT
check() {
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror "$@" -o "$dir/check"
    "$dir/check"
}
check -DHCI_SELFTEST hci.c
check -DHFP_SELFTEST hf.c sco.c
check -DMEDIA_SELFTEST media.c
check -DSCO_SELFTEST sco.c
check -DPHONE_SELFTEST phone.c hf.c media.c sco.c
${CC:-cc} -std=c11 -Wall -Wextra -Werror -DCONTROLLER_TRACE_SELFTEST \
    trace.c hci.c phone.c hf.c media.c sco.c -o "$dir/check"
for name in h4 vendor slip h5 h5vendor bcsp bcsp-bad-crc unknown; do
    "$dir/check" "$name" 2>/dev/null
done
echo 'BCSP fixture self-test passed (8 cases)'
