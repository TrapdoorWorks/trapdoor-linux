#!/bin/bash
# Build the kernel, its modules, the NAND driver and the device tree.   usage:  kernel/build.sh [work dir]
# Needs: aarch64-linux-gnu-gcc, make, flex, bison, bc, curl, python3 (on Debian/Ubuntu, also libssl-dev).
# KERNEL_TARBALL=<file> uses a copy you already have instead of downloading it.
set -e
HERE=$(dirname "$(readlink -f "$0")")
W=$(readlink -f "${1:-$HERE/../work}")/kernel
V=6.12.117
SHA=74e99aa5e60e242e0a165fed8cb2ea0d054bf7a401f01861d403d75733456613
export ARCH=arm64 CROSS_COMPILE=${CROSS_COMPILE:-aarch64-linux-gnu-}
S=$W/linux-$V; B=$W/build; O=$W/out
mkdir -p "$W" "$O"
T=${KERNEL_TARBALL:-$W/linux-$V.tar.xz}
[ -f "$T" ] || curl -fL -o "$T" "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$V.tar.xz"
echo "$SHA  $T" | sha256sum -c --quiet
rm -rf "$S" "$B"; tar -xf "$T" -C "$W"
for p in "$HERE"/patches/*.patch; do patch -d "$S" -p1 -s < "$p"; done
bash "$HERE/config.sh" "$S" "$B"
J=-j$(nproc)
make -C "$S" O="$B" $J Image modules
make -C "$S" O="$B" $J allwinner/sun50i-h6-orangepi-3.dtb
rm -rf "$W/nand"; cp -r "$HERE/nand" "$W/nand"
make -C "$B" $J M="$W/nand/kmod" modules
# the device tree is the Orange Pi 3 one, adjusted for this board
"$B/scripts/dtc/dtc" -q -I dtb -O dts -o "$W/opi3.dts" "$B/arch/arm64/boot/dts/allwinner/sun50i-h6-orangepi-3.dtb"
python3 "$HERE/../boot/make_dts.py" "$W/opi3.dts" "$W/thea1200.dts"
"$B/scripts/dtc/dtc" -q -I dts -O dtb -o "$O/thea1200.dtb" "$W/thea1200.dts"
rm -rf "$O/modroot"; make -C "$S" O="$B" $J INSTALL_MOD_PATH="$O/modroot" modules_install >/dev/null
cp "$B/arch/arm64/boot/Image" "$W/nand/kmod/thea_nand_blk.ko" "$O/"
ls -l "$O"
