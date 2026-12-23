#!/bin/bash
# Run thea-install against a file that stands in for the chip.   usage: installer/test.sh [work dir]
# Needs gcc and python3, and 1.2 GB in the work directory.
set -euo pipefail
HERE=$(dirname "$(readlink -f "$0")"); REPO=$HERE/..
W=${1:-$(mktemp -d)}; mkdir -p "$W"
gcc -O2 -Wall -Werror -I"$REPO/kernel/nand/ftl" -o "$W/thea-install" "$HERE/thea-install.c" "$REPO/kernel/nand/ftl/thea_nand.c"
B=139264                                        # one block of raw pages
# a chip of blank blocks, then: 1536 all zeros (as factory-bad blocks read), 3656 with the maker's mark on a blank page
rm -f "$W/chip"; head -c $((4096 * B)) /dev/zero | tr '\0' '\377' > "$W/chip"
zeros() { dd if=/dev/zero of="$W/chip" bs=1 seek=$1 count=$2 conv=notrunc status=none; }
dd if=/dev/zero of="$W/chip" bs=$B seek=1536 count=1 conv=notrunc status=none
zeros $((3656 * B + 2048)) 1
# and two that carry no mark, only listed
for b in 72 73; do dd if=/dev/zero of="$W/chip" bs=1024 seek=$((b * B / 1024 + 4)) count=1 conv=notrunc status=none; done
printf '# extra\n72\n73\n' > "$W/extra"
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

"$W/thea-install" --bad "$W/extra" --chip "$W/chip" scan "$W/bad"
[ "$(tr '\n' ' ' < "$W/bad")" = "72 73 1536 3656 " ] || fail "the scan found: $(tr '\n' ' ' < "$W/bad")"
cp "$W/chip" "$W/chip.before"
kept() { cmp <(block $1) <(dd if="$W/chip.before" bs=$B skip=$1 count=1 status=none); }
run check "$W/boot.stream"
run wipe
for b in 0 1 63 500 4095; do is_byte $b 377 || fail "block $b is not erased"; done
for b in 72 73 1536 3656; do kept $b || fail "bad block $b was touched"; done
# a marked block stays, even when the list does not name it
: > "$W/empty"; "$W/thea-install" --bad "$W/empty" --chip "$W/chip" wipe > /dev/null
for b in 1536 3656; do kept $b || fail "marked block $b was erased without a list"; done

run raw 480 "$W/page.raw"
cmp <(block 480; block 481 | head -c $((6 * 2176))) "$W/page.raw" || fail "the page image did not arrive"
run raw 72 "$W/page.raw" && fail "wrote to a bad block"
is_byte 72 377 || fail "a page image went to block 72"       # the run without a list erased it

run stream "$W/boot.stream"
# 703 KB of image is 11 blocks from 64; 72 and 73 are stepped over
for b in 64 71 74 76; do is_byte $b 377 && fail "block $b holds nothing"; done
is_byte 77 377 || fail "the image is longer than expected"
for b in 72 73; do is_byte $b 377 || fail "the image went to bad block $b"; done

head -c 100 "$W/boot.stream" > "$W/short"; run check "$W/short" && fail "took a cut-off image"
rm -f "$W/chip" "$W/chip.before"
echo "all tests passed"
