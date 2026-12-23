#!/bin/bash
# Build Debian's Mesa graphics libraries without LLVM, for this machine's GPU only (panfrost), and repack Debian's own
# packages around them. LLVM takes about 150 MB on the root and panfrost does not use it when the machine is running.
#
# usage: rootfs/mesa.sh <output directory for the .deb files>
# Runs as root on Debian 13 arm64, in a container that can be thrown away: it installs Mesa's build dependencies.
set -euo pipefail
[ $# = 1 ] || { sed -n 's/^# \{0,1\}//; 2,6p' "$0"; exit 2; }
OUT=$(realpath -m "$1")
W=$(mktemp -d)
mkdir -p "$OUT"

sed -i 's/^Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/debian.sources
apt-get update
apt-get install -y --no-install-recommends dpkg-dev
apt-get build-dep -y mesa

cd "$W"
apt-get source mesa
cd mesa-*/
meson setup "$W/build" --prefix=/usr --libdir=lib/aarch64-linux-gnu --buildtype=release -Db_ndebug=true \
  -Dllvm=disabled -Dgallium-drivers=panfrost,softpipe -Dvulkan-drivers= -Dglvnd=enabled -Dplatforms=x11,wayland \
  -Dgallium-va=disabled -Dgallium-vdpau=disabled
ninja -C "$W/build"
DESTDIR="$W/dest" meson install -C "$W/build" > "$W/install.log"

# Debian's packages, with our libraries in place of theirs and without the dependency on LLVM
mkdir "$W/orig" "$W/pkg"; cd "$W/orig"
apt-get download mesa-libgallium libgl1-mesa-dri libegl-mesa0 libglx-mesa0 libgbm1
for deb in *.deb; do
  P=$W/pkg/${deb%%_*}
  dpkg-deb -R "$deb" "$P"
  old=$(dpkg-deb -f "$deb" Version); new=$old+nollvm1
  while read -r theirs; do
    name=${theirs##*/}
    case $name in libgallium-*) name='libgallium-*.so' ;; esac
    ours=$(find "$W/dest" -type f -name "$name" | head -n1)
    [ -n "$ours" ] || { echo "our build has no $name, which $deb ships"; exit 1; }
    rm "$theirs"
    install -m 644 "$ours" "${theirs%/*}/${ours##*/}"
    strip --strip-unneeded "${theirs%/*}/${ours##*/}"
  done < <(find "$P" -type f -name '*.so*')
  sed -i -E "/^Depends:/{s/libllvm[0-9]+( \([^)]*\))?(, )?//g; s/, *$//}; s/\(= ${old//+/\\+}\)/(= $new)/g; s/^Version: .*/Version: $new/" \
    "$P/DEBIAN/control"
  rm -f "$P/DEBIAN/md5sums"
  dpkg-deb --root-owner-group -b "$P" "$OUT/${deb%%_*}_nollvm_arm64.deb"
done
ls -l "$OUT"
