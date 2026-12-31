#!/bin/bash
# Make the folder that trapdoor starts Linux from (docs/app.md).
# usage: app/build.sh <finished root tree, with the kernel's modules> <Image> <thea1200.dtb> <new out folder>
# The tree is changed. Run as root, or under one fakeroot together with whatever unpacked the tree: owners are kept.
# SYSTEM_MB and HOME_MB are the sizes of the two writable images. Needs: mksquashfs mke2fs depmod python3 aarch64-linux-gnu-gcc
set -euo pipefail
[ $# = 4 ] || { sed -n '2,6s/^# \{0,1\}//p' "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
T=$(realpath "$1") IMAGE=$(realpath "$2") DTB=$(realpath "$3") OUT=$(realpath -m "$4")
CC=${CC_ARM64:-aarch64-linux-gnu-gcc}
[ "$(id -u)" = 0 ] || { echo "run this as root or under fakeroot"; exit 1; }
[ -d "$T/debootstrap" ] || [ ! -x "$T/usr/bin/busybox" ] || [ ! -d "$T/usr/lib/modules" ] && { echo "$T is not a finished tree with modules"; exit 1; }
[ ! -e "$OUT" ] || { echo "$OUT is already there"; exit 1; }
mkdir -p "$OUT"
W=$(mktemp -d)

# what only makes sense for a system on the NAND
rm -f "${T:?}"/usr/local/sbin/thea-{installer,backup,restore,update} "${T:?}"/etc/thea-{keep,usb,restart}.sh \
  "${T:?}"/usr/local/lib/trapdoor/installer/*
cp -r "$here/files/." "$T/"
chmod 644 "$T/etc/inittab"; chmod 755 "$T"/usr/local/sbin/{reboot,shutdown}
chmod 644 "$T"/etc/thea-kickstarts.sh "$T"/etc/skel/.config/amiberry/amiberry.conf
for h in "$T"/home/*/; do cat "$T"/etc/skel/.config/amiberry/amiberry.conf > "$h/.config/amiberry/amiberry.conf"; done      # keeps the owner
S=$T/usr/local/lib/trapdoor/splash
mkdir -p "$S" "$T/mnt/usb"
python3 -c 'import lzma,sys; sys.stdout.buffer.write(lzma.open(sys.argv[1]).read())' "$here/../splash/still.raw.xz" > "$S/still.raw"
"$CC" -O3 -Wall -Werror -static -s -pthread -o "$S/handoff" "$here/../splash/dive.c" -lm
# ties system.img to this root.squashfs
base=$(python3 -c 'import uuid; print(uuid.uuid4())')
echo "$base" > "$T/etc/thea-base"

python3 "$here/../boot/ramdisk/build.py" "$T/usr" "$T/usr/bin/busybox" - "$OUT/initrd" --app "$here/init" "$here/leave"

mkdir -p "$W/upper" "$W/work"; chmod 755 "$W" "$W/upper"; echo "$base" > "$W/base"
mke2fs -q -t ext4 -m 0 -E lazy_itable_init=0,lazy_journal_init=0 -L thea-system -d "$W" "$OUT/system.img" "${SYSTEM_MB:-512}M"
mke2fs -q -t ext4 -m 0 -E lazy_itable_init=0,lazy_journal_init=0 -L thea-home -d "$T/home" "$OUT/home.img" "${HOME_MB:-1024}M"
# /home itself stays, empty: home.img goes there
mksquashfs "$T" "$OUT/root.squashfs" -noappend -comp gzip -no-xattrs -no-progress -quiet -wildcards -e 'home/*'
cp "$IMAGE" "$OUT/Image"; cp "$DTB" "$OUT/thea1200.dtb"
printf 'name=Linux\nkernel=Image\ninitrd=initrd\ndtb=thea1200.dtb\n' > "$OUT/app.txt"
rm -f "${W:?}/base"
ls -l "$OUT"
