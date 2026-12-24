#!/bin/bash
# Build the root file system as a tar file, on a PC and without root rights: Debian 13's first stage, our services, programs
# and the kernel modules. The second stage runs on the ARM processor: unpack the tar file there and run /finish.sh in a chroot.
#
# usage: rootfs/build.sh <work directory, on a Linux file system> <kernel output (kernel/build.sh's out)> <out.tar.gz>
# With - for the kernel output the modules are left out; add-modules.sh puts them in later.
# Needs: curl wget gpgv xz dpkg unshare make python3, aarch64-linux-gnu-gcc, and Debian's archive keyring (KEYRING=path, default below).
# Downloads from MIRROR (signatures checked) and Amiberry from its releases on GitHub (checksum checked).
# MESA_DEBS=<directory> takes the Mesa packages built by mesa.sh in place of Debian's.
# ONLY_OURS=1 adds our part to a tree that is already there (no download), for working on the scripts.
set -euo pipefail
[ $# = 3 ] || { sed -n 's/^# \{0,1\}//; 2,10p' "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
W=$(realpath -m "$1"); K=$2; [ "$K" = - ] || K=$(realpath "$K"); OUT=$(realpath -m "$3")
KEYRING=${KEYRING:-/usr/share/keyrings/debian-archive-keyring.gpg}
MIRROR=${MIRROR:-http://deb.debian.org/debian}
CC=${CC_ARM64:-aarch64-linux-gnu-gcc}
# Amiberry's official release for Debian 13; AMIBERRY_ZIP=path uses a copy that is already here
AMI_URL=https://github.com/BlitterStudio/amiberry/releases/download/v8.6.0/amiberry-v8.6.0-debian-trixie-arm64.zip
AMI_SHA=6540c590860d0013d6e03e87d2039cbc1d05ffaaf35604a0a0c41c108f1f1659
R=$W/tree
[ "$K" = - ] || [ -d "$K/modroot/lib/modules" ] || { echo "no kernel modules in $K/modroot: run kernel/build.sh first"; exit 1; }

first_stage() {
  [ -f "$KEYRING" ] || { echo "no Debian keyring at $KEYRING (package debian-archive-keyring, or set KEYRING)"; exit 1; }
  mkdir -p "$W/dl" "$W/host"; cd "$W/dl"
  # debootstrap itself, checked against the signed index
  curl -fsS -o InRelease "$MIRROR/dists/trixie/InRelease"
  gpgv --keyring "$KEYRING" -o - InRelease > Release 2> gpgv.log || { cat gpgv.log; exit 1; }
  curl -fsS -o Packages.xz "$MIRROR/dists/trixie/main/binary-amd64/Packages.xz"
  sum=$(awk '$3=="main/binary-amd64/Packages.xz" && length($1)==64 {print $1}' Release)
  echo "$sum  Packages.xz" | sha256sum -c --quiet
  xz -dkf Packages.xz
  read -r path h < <(awk '$1=="Package:"{on=($2=="debootstrap")} on&&$1=="Filename:"{f=$2} on&&$1=="SHA256:"{print f, $2; exit}' Packages)
  [ -f "${path##*/}" ] || curl -fsS -o "${path##*/}" "$MIRROR/$path"
  echo "$h  ${path##*/}" | sha256sum -c --quiet
  dpkg -x "${path##*/}" "$W/host"
  local H=$W/host want
  # without real root: no device nodes (/dev stays empty anyway) and no check that they can be made
  printf '\ncheck_sane_mount () { :; }\nsetup_devices () { :; }\n' >> "$H/usr/share/debootstrap/functions"
  rm -rf "$R"
  want=$(sed -e 's/#.*//' "$here/packages.txt" | xargs | tr ' ' ',')
  DEBOOTSTRAP_DIR=$H/usr/share/debootstrap TAR_OPTIONS=--no-same-owner unshare -r "$H/usr/sbin/debootstrap" --foreign \
    --arch=arm64 --variant=minbase --include="$want" --keyring="$KEYRING" trixie "$R" "$MIRROR"
}

amiberry() {
  mkdir -p "$W/dl" "$R/root"
  local zip=${AMIBERRY_ZIP:-$W/dl/amiberry.zip}
  [ -f "$zip" ] || curl -fsSL -o "$zip" "$AMI_URL"
  echo "$AMI_SHA  $zip" | sha256sum -c --quiet
  rm -rf "$R/root/amiberry"; mkdir "$R/root/amiberry"
  # finish.sh installs it
  python3 -I -c 'import sys,zipfile; z=zipfile.ZipFile(sys.argv[1]); [open(sys.argv[2]+"/"+n.split("/")[-1],"wb").write(z.read(n)) for n in z.namelist() if n.endswith(".deb")]' "$zip" "$R/root/amiberry"
}

ours() {
  mkdir -p "$R"/{etc,usr/bin,usr/sbin,usr/lib,usr/local/bin,usr/local/sbin,proc,sys,dev,run,tmp,root,mnt/usb,mnt/data,var/lib/thea}
  chmod 1777 "$R/tmp"; chmod 700 "$R/root"
  # files/ (modes are set here: a checkout made on Windows has no executable bits)
  cp -r "$here/files/." "$R/"
  chmod 644 "$R"/etc/fstab "$R"/etc/hostname "$R"/etc/inittab "$R"/etc/skel/.config/amiberry/amiberry.conf
  chmod 755 "$R"/etc/rc.thea "$R"/etc/thea-udhcpc.script "$R"/usr/local/sbin/* "$R"/usr/local/bin/amiga
  "$CC" -O2 -Wall -static -pthread -o "$R/usr/local/sbin/thea-cpuclk" "$here/../tools/thea-cpuclk.c"
  "$CC" -O2 -Wall -static -o "$R/usr/local/sbin/thea-button" "$here/../tools/thea-button.c"
  "$CC" -O2 -Wall -static -o "$R/usr/local/bin/bigfont" "$here/../tools/bigfont.c"
  [ "$K" = - ] || sh "$here/add-modules.sh" "$R" "$K"
  ln -sfn ../bin/busybox "$R/usr/sbin/init"
  ln -sfn openssh/sftp-server "$R/usr/lib/sftp-server"
  echo "trapdoor-linux root, built $(date -u +%F)" > "$R/etc/thea-root"
  printf '127.0.0.1 localhost\n127.0.1.1 thea1200\n::1 localhost\n' > "$R/etc/hosts"
  install -m 755 "$here/finish.sh" "$R/finish.sh"
  install -m 755 "$here/trim.sh" "$R/trim.sh"
}

[ -n "${ONLY_OURS:-}" ] || first_stage
ours
amiberry
rm -rf "$R/root/mesa"
[ -z "${MESA_DEBS:-}" ] || { mkdir "$R/root/mesa"; cp "$MESA_DEBS"/*.deb "$R/root/mesa/"; }
mkdir -p "$(dirname "$OUT")"
tar -C "$R" --numeric-owner --owner=0 --group=0 --exclude='./dev/*' --exclude='./proc/*' --exclude='./sys/*' -czf "$OUT" .
echo "tree: $(du -sh "$R" | cut -f1)   tar: $(du -h "$OUT" | cut -f1)"
