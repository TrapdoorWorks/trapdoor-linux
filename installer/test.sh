#!/bin/bash
# Run thea-install against a file that stands in for the chip.   usage: installer/test.sh [work dir]
# Needs gcc and python3, and 600 MB in the work directory.
set -euo pipefail
HERE=$(dirname "$(readlink -f "$0")"); REPO=$HERE/..
W=${1:-$(mktemp -d)}; mkdir -p "$W"
gcc -O2 -Wall -Werror -I"$REPO/kernel/nand/ftl" -o "$W/thea-install" "$HERE/thea-install.c" "$REPO/kernel/nand/ftl/thea_nand.c"
B=139264                                        # one block of raw pages
printf '# bad blocks\n72\n73 1536\n3656\n' > "$W/bad"
rm -f "$W/chip"; truncate -s $((4096 * B)) "$W/chip"          # all zeros: nothing is erased yet
run() { "$W/thea-install" --bad "$W/bad" --chip "$W/chip" "$@"; }
block() { dd if="$W/chip" bs=$B skip=$1 count=1 status=none; }
is_byte() { [ "$(block $1 | tr -d "\\$2" | wc -c)" = 0 ]; }    # <block> <octal>: the block holds only that byte
fail() { echo "TEST FAILED: $*"; exit 1; }

python3 -I -B - "$REPO" "$W" <<'EOF'
import os, sys
sys.path.insert(0, sys.argv[1] + '/boot')
import pack
w = sys.argv[2]
open(w + '/boot.stream', 'wb').write(pack.pack([('Image', os.urandom(700000), 0x44000000), ('dtb', os.urandom(3000), 0x4fa00000)]))
open(w + '/page.raw', 'wb').write(os.urandom(2176 * 70))
EOF

run check "$W/boot.stream"
run wipe
for b in 0 1 63 500 4095; do is_byte $b 377 || fail "block $b is not erased"; done
for b in 72 73 1536 3656; do is_byte $b 000 || fail "bad block $b was touched"; done

run raw 480 "$W/page.raw"
cmp <(block 480; block 481 | head -c $((6 * 2176))) "$W/page.raw" || fail "the page image did not arrive"
run raw 72 "$W/page.raw" && fail "wrote to a bad block"
is_byte 72 000 || fail "bad block 72 was touched"

run stream "$W/boot.stream"
# 703 KB of image is 11 blocks from 64; 72 and 73 are stepped over
for b in 64 71 74 76; do is_byte $b 377 && fail "block $b holds nothing"; done
is_byte 77 377 || fail "the image is longer than expected"
for b in 72 73; do is_byte $b 000 || fail "bad block $b was touched"; done

head -c 100 "$W/boot.stream" > "$W/short"; run check "$W/short" && fail "took a cut-off image"
rm -f "$W/chip"
echo "all tests passed"
