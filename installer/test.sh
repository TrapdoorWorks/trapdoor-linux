#!/bin/bash
# Run thea-install against a file that stands in for the chip.   usage: installer/test.sh [work dir]
# Needs gcc and python3, and 1.8 GB in the work directory.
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
# restore: an image with data in a few blocks, blank pages inside one, a bad block of its own and a good block of zeros
python3 -I -B - "$W" <<'PY'
import os, sys
B = 139264
with open(sys.argv[1] + '/image', 'wb') as f:
    blank = b'\xff' * B
    for b in range(4096):
        if b in (0, 2, 5, 100, 4000): f.write(os.urandom(B))
        elif b == 200: f.write(os.urandom(2176) + b'\xff' * (B - 4352) + os.urandom(2176))
        elif b in (300, 1536): f.write(bytes(B))
        else: f.write(blank)
PY
image() { dd if="$W/image" bs=$B skip=$1 count=1 status=none; }
printf '72\n73\n' > "$W/bad2"; "$W/thea-install" --bad "$W/bad2" --chip "$W/chip" scan "$W/bad" > /dev/null
run fits "$W/image"
run wipe > /dev/null
run restore "$W/image"
for b in 0 2 5 100 200 4000; do cmp <(block $b) <(image $b) || fail "block $b was not restored"; done
for b in 1 300 301; do is_byte $b 377 || fail "block $b should be erased"; done
is_byte 1536 000 || fail "bad block 1536 was touched"
# data for a block that is bad here moves to a spare pair, and the bad block gets a mark
printf '100\n' > "$W/bad3"; "$W/thea-install" --bad "$W/bad3" --chip "$W/chip" wipe > /dev/null
"$W/thea-install" --bad "$W/bad3" --chip "$W/chip" restore "$W/image" | tee "$W/fit.log" | grep -v restoring
to=$(sed -n 's/^block 100 or 101 is bad here: their data goes to blocks \([0-9]*\) .*/\1/p' "$W/fit.log")
[ -n "$to" ] || fail "nothing was moved"
cmp <(block $to) <(image 100) || fail "block 100's data is not in block $to"
is_byte 100 000 || fail "block 100 was not marked"
is_byte 101 377 || fail "block 101 should be left erased"
# boot0 with a bad copy: the others carry it; with none left, refused
printf '2\n' > "$W/bad3"; "$W/thea-install" --bad "$W/bad3" --chip "$W/chip" fits "$W/image" || fail "one bad boot0 block stopped it"
printf '0\n2\n' > "$W/bad3"; "$W/thea-install" --bad "$W/bad3" --chip "$W/chip" fits "$W/image" && fail "restored with no block for boot0"
head -c 1000000 "$W/image" > "$W/short"; run fits "$W/short" && fail "took a cut-off chip image"
# backup: pages in the stock format, some with flipped bits, plus pages in no known format
cat > "$W/pages.c" <<'C'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "thea_nand.h"
/* writes <chip> (with damage) and <want> (what a backup of it should hold) */
int main(int argc, char **argv)
{
	static uint8_t clean[THEA_RAW176], dirty[THEA_RAW176], zero[THEA_RAW176], data[THEA_DATA_SIZE];
	FILE *chip = fopen(argv[1], "wb"), *want = fopen(argv[2], "wb");
	thea_nand_init();
	srand(1);
	for (unsigned b = 0; b < 4096; b++)
		for (unsigned p = 0; p < 64; p++) {
			const uint8_t tag[8] = { 0xff, 0x41, b >> 8, b & 255, p, 0, 0, 0 };
			memset(clean, 0xff, sizeof clean);
			if (b == 1536) memset(clean, 0, sizeof clean);
			else if (b == 0) for (int i = 0; i < THEA_RAW176; i++) clean[i] = rand();        /* another format */
			else if ((b == 5 || b == 200 || b == 4000) && p != 7) {
				for (int i = 0; i < THEA_DATA_SIZE; i++) data[i] = rand();
				thea_page_encode176(data, tag, p, clean);
			}
			memcpy(dirty, clean, sizeof dirty);
			if (b == 5 && p < 4) for (int k = 0; k < 6; k++) dirty[(p * 331 + k * 353) % THEA_RAW176] ^= 1 << k;
			if (b == 200 && p == 7) dirty[100] ^= 4;                                          /* a stray bit on a blank page */
			fwrite(dirty, 1, sizeof dirty, chip);
			fwrite(b == 1536 ? zero : clean, 1, sizeof clean, want);
		}
	return fclose(chip) || fclose(want);
}
C
gcc -O2 -Wall -Werror -I"$REPO/kernel/nand/ftl" -o "$W/pages" "$W/pages.c" "$REPO/kernel/nand/ftl/thea_nand.c"
"$W/pages" "$W/chip" "$W/want"
echo 1536 > "$W/bad"
rm -f "$W/backup" "$W/backup.part"
run backup "$W/backup"
cmp "$W/backup" "$W/want" || fail "the backup is not the clean image"
grep -q "^4 pages repaired" "$W/backup.details" || fail "the flipped bits were not reported"
[ "$(wc -l < "$W/backup.unchecked")" = 64 ] || fail "block 0 should be the only unchecked pages"
run backup "$W/backup" && fail "wrote over a backup"
# and it goes back: onto an erased chip, then compared
head -c $((4096 * B)) /dev/zero | tr '\0' '\377' > "$W/chip"
dd if=/dev/zero of="$W/chip" bs=$B seek=1536 count=1 conv=notrunc status=none
run restore "$W/backup"
cmp "$W/chip" "$W/want" || fail "restoring the backup did not give the chip back"
rm -f "$W/chip" "$W/want" "$W/backup"
# the one image for Linux: put together, then restored around bad blocks in the startup area, the file system and U-Boot
P=131072
{ printf 'UBI#'; head -c $((P - 4)) /dev/urandom; head -c 4096 /dev/urandom; head -c $((P - 4096)) /dev/zero | tr '\0' '\377'
  head -c $((2 * P)) /dev/urandom; } > "$W/linux.ubi"
head -c $((2176 * 24)) /dev/urandom > "$W/boot0.raw"
head -c $((2176 * 402)) /dev/urandom > "$W/uboot.raw"
"$W/thea-install" image "$W/one" "$W/boot0.raw" "$W/uboot.raw" "$W/boot.stream" "$W/linux.ubi" || fail "no image"
one() { dd if="$W/one" bs=$B skip=$1 count=1 status=none; }
printf '2\n66\n482\n513\n' > "$W/bad4"
head -c $((4096 * B)) /dev/zero | tr '\0' '\377' > "$W/chip"
"$W/thea-install" --bad "$W/bad4" --chip "$W/chip" restore "$W/one" | grep -v restoring || fail "the image was not restored"
same() { cmp <(block $1) <(one $2) || fail "block $1 of the chip should hold block $2 of the image"; }
same 0 0; same 4 4; same 65 65; same 67 66; same 480 480; same 496 496
same 512 512; same 514 513; same 515 514; same 516 515
for b in 2 66 482 513; do is_byte $b 000 || fail "block $b was not marked"; done
printf '0\n2\n4\n6\n' > "$W/bad4"
"$W/thea-install" --bad "$W/bad4" --chip "$W/chip" fits "$W/one" && fail "installed with no block for boot0"
printf '482\n498\n' > "$W/bad4"
"$W/thea-install" --bad "$W/bad4" --chip "$W/chip" fits "$W/one" && fail "installed with no whole U-Boot"

# reading the stock layout with damage in it: the right data or a refusal, never an older copy
gcc -O2 -Wall -Werror -I"$REPO/kernel/nand/ftl" -o "$W/test-scan" "$HERE/test-scan.c" "$REPO/kernel/nand/ftl/thea_nand.c"
"$W/test-scan" || fail "the scan of the stock layout"
rm -f "$W/test-scan"

# the built-in games, unpacked as the installer does it: the last one is damaged and must not get its name
if BB=$(command -v busybox); then
  G=$W/games; mkdir -p "$G"
  for n in 1 2 3; do head -c 300000 /dev/urandom > "$G/$n.uss"; (cd "$G" && gzip -k $n.uss); done
  { head -c 777 /dev/zero; cat "$G/1.uss.gz"; echo "something else"; cat "$G/2.uss.gz"; head -c 99 /dev/zero; cat "$G/3.uss.gz"; } > "$G/bod"
  printf '\377\377' | dd of="$G/bod" bs=1 seek=$(($(stat -c %s "$G/bod") - 150000)) conv=notrunc status=none
  mkdir -p "$G/out"
  { sed -n '/^unpack()/,/^}/p' "$HERE/init" | sed 's|/proc/sys/vm/drop_caches|/dev/null|'
    echo 'R=$1; while read -r off name; do unpack $off "$2/$name" && echo "$name"; done; true'; } > "$G/unpack.sh"
  got=$("$W/thea-install" gzips "$G/bod" | "$BB" sh "$G/unpack.sh" "$G/bod" "$G/out" | tr '\n' ' ')
  [ "$got" = "1.uss 2.uss " ] || fail "games unpacked: $got"
  cmp "$G/1.uss" "$G/out/1.uss" && cmp "$G/2.uss" "$G/out/2.uss" || fail "a game is not what was packed"
  [ "$(ls "$G/out" | wc -l)" = 2 ] || fail "a damaged game was left behind"
  rm -rf "$G"
fi

# any pattern of bad blocks: thousands against the placement alone, then whole installs read back as the machine would
gcc -O2 -Wall -Werror -I"$REPO/kernel/nand/ftl" -o "$W/test-bad" "$HERE/test-bad.c" "$REPO/kernel/nand/ftl/thea_nand.c"
"$W/test-bad" fit 20000 || fail "placing around bad blocks"
for seed in $(seq 1 ${INSTALLS:-25}); do
  "$W/test-bad" pattern $seed > "$W/bad5"
  head -c $((4096 * B)) /dev/zero | tr '\0' '\377' > "$W/chip"
  # every other one is marked on the chip, as from the factory; the rest are only listed
  for b in $(sed -n '1~2p' "$W/bad5"); do dd if=/dev/zero of="$W/chip" bs=$B seek=$b count=1 conv=notrunc status=none; done
  "$W/thea-install" --bad "$W/bad5" --chip "$W/chip" scan "$W/bad6" > /dev/null || fail "scan, pattern $seed"
  "$W/thea-install" --bad "$W/bad6" --chip "$W/chip" wipe > /dev/null || fail "wipe, pattern $seed"
  "$W/thea-install" --bad "$W/bad6" --chip "$W/chip" restore "$W/one" > "$W/inst.log" || fail "install, pattern $seed: $(tail -3 "$W/inst.log")"
  "$W/test-bad" read "$W/chip" "$W/one" "$W/boot.stream" "$W/bad6" || fail "pattern $seed: $(tr '\n' ' ' < "$W/bad6")"
done
echo "${INSTALLS:-25} whole installs with bad blocks read back"
rm -f "$W/test-bad" "$W/bad5" "$W/bad6" "$W/inst.log"
rm -f "$W/linux.ubi" "$W/boot0.raw" "$W/uboot.raw" "$W/one" "$W/chip"

# an update: the new system beside the old, sharing what is unchanged; your files and accounts come across
O=$W/up/old N=$W/up/new D=$W/up/dest
for r in "$O" "$N"; do mkdir -p $r/usr/bin $r/etc $r/home $r/root $r/usr/lib/modules/1; echo same > $r/usr/bin/same; echo conf > $r/etc/same; ln -s same $r/usr/bin/link; done
echo old > $O/usr/bin/tool; echo new > $N/usr/bin/tool; chmod 755 $O/usr/bin/tool $N/usr/bin/tool
printf 'root:x:0:\nguru:x:1000:\n' > $O/etc/passwd; printf 'root:x:0:\nfresh:x:101:\n' > $N/etc/passwd
printf 'root:$old:1\n' > $O/etc/shadow; printf 'root:*:1\n' > $N/etc/shadow; echo mine > $O/etc/hostname; echo theirs > $N/etc/hostname
mkdir -p $O/home/guru $O/etc/ssh $N/etc/ssh; echo work > $O/home/guru/disk.adf; echo key > $O/etc/ssh/ssh_host_ed25519_key; echo set > $O/root/settings
echo default > $N/root/settings; echo extra > $N/root/newfile
"$W/thea-install" merge "$N" "$O" "$D" > "$W/merge.log" || fail "merge"
grep -q "unchanged and shared" "$W/merge.log" || fail "merge"
grep -Eq "^copying: ([0-9]+) of \1 files" "$W/merge.log" || fail "the progress did not reach the end: $(cat $W/merge.log)"
diff -r --no-dereference "$N" "$D" || fail "the merged tree is not the new system"
[ $D/usr/bin/same -ef $O/usr/bin/same ] || fail "an unchanged file was not shared"
[ $D/usr/bin/tool -ef $O/usr/bin/tool ] && fail "a changed file was shared"
[ $D/etc/same -ef $O/etc/same ] && fail "a file under etc was shared"
( eval "$(sed -n '/^carry_over()/,/^}/p' "$HERE/init")"; carry_over "$O" "$D" ) || fail "carrying over"
[ "$(cut -d: -f1 $D/etc/passwd | tr '\n' ' ')" = "root guru fresh " ] || fail "accounts: $(cat $D/etc/passwd)"
grep -q '^root:\$old:' $D/etc/shadow || fail "the password was lost"
[ "$(cat $D/etc/hostname $D/root/settings $D/root/newfile | tr '\n' ' ')" = "mine set extra " ] || fail "own settings"
[ $D/home/guru/disk.adf -ef $O/home/guru/disk.adf ] || fail "home was not shared"
[ -f $D/etc/ssh/ssh_host_ed25519_key ] || fail "the host key was lost"
[ -e $D/root.new ] || [ -e $D/home.new ] && fail "left something behind"
# and if the new one never comes up, the old one is started again
( eval "$(sed -n '/BEGIN pick_root/,/END pick_root/p' "$REPO/boot/ramdisk/init")"
  R=$W/up/disk; for r in a b; do mkdir -p $R/roots/$r/usr/bin $R/roots/$r/etc; touch $R/roots/$r/etc/inittab; : > $R/roots/$r/usr/bin/busybox; : > $R/roots/$r/usr/bin/bash; chmod +x $R/roots/$r/usr/bin/*; done
  echo a > $R/roots/previous; echo a > $R/roots/proven; echo b > $R/roots/selected
  [ "$(pick_root $R)" = $R/roots/b ] || exit 1; [ "$(cat $R/roots/trying)" = b ] || exit 2
  [ "$(pick_root $R)" = $R/roots/a ] || exit 3; [ "$(cat $R/roots/selected $R/roots/failed | tr '\n' ' ')" = "a b " ] || exit 4
  [ "$(pick_root $R)" = $R/roots/a ] ) || fail "going back to the old system (step $?)"
rm -rf "$W/up"

# the menu, fed input events through a pipe
gcc -O2 -Wall -Werror -o "$W/thea-menu" "$HERE/thea-menu.c"
cat > "$W/feed.py" <<'PY'
import struct, sys, time
codes = {'up': (1, 103), 'down': (1, 108), 'enter': (1, 28), 'pad': (1, 0x120)}
with open(sys.argv[1], 'wb', buffering=0) as f:
    def ev(kind, code, value): f.write(struct.pack('llHHi', 0, 0, kind, code, value))
    for word in sys.argv[2:]:
        name, _, how = word.partition(':')
        if name == 'wait': time.sleep(float(how))
        elif name == 'stick': ev(3, 1, int(how))
        else:
            if how != 'release': ev(*codes[name], 1)
            if how != 'press': ev(*codes[name], 0)
        time.sleep(0.05)
    time.sleep(1)
PY
menu() { # <expected> <feed...>
  local want=$1 got=0; shift
  rm -f "$W/events"; mkfifo "$W/events"
  python3 -I "$W/feed.py" "$W/events" "$@" 2>/dev/null &
  timeout 20 "$W/thea-menu" --dev "$W/events" --out /dev/null --hold 3 title one two three || got=$?
  wait || true
  [ $got = "$want" ] || fail "menu: $* chose $got, not $want"
}
menu 1 enter
menu 2 down enter
menu 2 stick:255 stick:128 enter                      # the pad's stick
menu 2 up up pad                                      # wraps round; a pad button chooses
menu 1 down down enter up up enter                    # a tap on the hold item does nothing
menu 3 up enter:press wait:3.5 enter:release          # held: taken
menu 1 up enter:press wait:1 enter:release down enter # let go early: not taken
menu 1 enter:release down up enter                    # a button still down from before counts for nothing
rm -f "$W/events" "$W/feed.py" "$W/thea-menu"
echo "all tests passed"
