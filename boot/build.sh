#!/bin/bash
# Build the boot chain: BL31, U-Boot and the first stage (boot0) as NAND images.   usage:  boot/build.sh [work dir]
# Writes nothing to any machine. Needs: aarch64-linux-gnu-gcc, make, git, flex, bison, bc, swig, python3 with its
# headers and setuptools, libssl-dev, uuid-dev.
# TFA_REPO / UBOOT_REPO may point at clones you already have.
set -e
HERE=$(dirname "$(readlink -f "$0")")
W=$(readlink -f "${1:-$HERE/../work}")/boot
TFA_REPO=${TFA_REPO:-https://github.com/ARM-software/arm-trusted-firmware.git}
UBOOT_REPO=${UBOOT_REPO:-https://source.denx.de/u-boot/u-boot.git}
TFA_COMMIT=1d5aa939bc8d3d892e2ed9945fa50e36a1a924cc       # v2.14.0
UBOOT_COMMIT=5508406582f6f7120dce0c4b3059819a41788db2     # v2026.10
export CROSS_COMPILE=${CROSS_COMPILE:-aarch64-linux-gnu-}
J=-j$(nproc)
O=$W/out
mkdir -p "$O"
fetch() { rm -rf "$2"; git clone -q "$1" "$2"; git -C "$2" checkout -q "$3"; }

fetch "$TFA_REPO" "$W/tf-a" $TFA_COMMIT
patch -d "$W/tf-a" -p1 -s < "$HERE/tf-a/thea1200.patch"
make -C "$W/tf-a" PLAT=sun50i_h6 DEBUG=0 SUNXI_SETUP_REGULATORS=0 PRELOADED_BL33_BASE=0x4a001000 LOG_LEVEL=40 $J bl31
export BL31=$W/tf-a/build/sun50i_h6/release/bl31.bin
# the power-controller firmware is only a placeholder: 1 KB of zeros
head -c 1024 /dev/zero > "$W/scp-zero.bin"; export SCP=$W/scp-zero.bin

fetch "$UBOOT_REPO" "$W/u-boot" $UBOOT_COMMIT
cd "$W/u-boot"
for p in "$HERE"/u-boot/*.patch; do patch -p1 -s < "$p"; done
cp -r "$HERE/u-boot/new/." .
C="./scripts/config --file .config"
# What the boot loader does: read the kernel and ramdisk from block 64, wait for the power button, boot Linux.
# Two taps of the button, with a USB stick that holds baremetal/bin/Emu68.img, start that instead (bare metal, from
# https://github.com/TrapdoorWorks/BareMetal1200), with the Kickstart that the stick's default configuration names, or
# baremetal/roms/kick31.rom.
# No random seed is passed on: the kernel seeds itself from the SoC's random generator.
# the sockets' 5 V (PM0 out, high) comes first, so that a stick is awake by the time the button is pressed
# (names of their own: an environment variable hides a loop variable of the same name)
POWER='setexpr.l thea_pc *0x07022024; setexpr thea_pc ${thea_pc} "|" 7; setexpr thea_pc ${thea_pc} "^" 6; mw.l 0x07022024 ${thea_pc}; setexpr.l thea_pd *0x07022034; setexpr thea_pd ${thea_pd} "|" 1; mw.l 0x07022034 ${thea_pd}; '
# every drive is tried; Emu68.img is what says a drive has bare metal on it
FIND='for thea_n in 0 1 2 3; do if test -z "${thea_dev}"; then if load usb ${thea_n} 0x44000000 baremetal/bin/Emu68.img; then setenv thea_dev ${thea_n}; fi; fi; done; '
# from a configuration only the one key asked for is imported, so that no other key can hide a variable used here
KICK='setenv config; setenv kickstart; setenv thea_size; '
KICK+='if load usb ${thea_dev} 0x43200000 baremetal/configs/default.txt; then env import -t -r 0x43200000 ${filesize} config; fi; '
KICK+='if test -n "${config}"; then if load usb ${thea_dev} 0x43200000 "baremetal/configs/${config}.cfg"; then env import -t -r 0x43200000 ${filesize} kickstart; fi; fi; '
KICK+='if test -n "${kickstart}"; then if load usb ${thea_dev} 0x48000000 "baremetal/${kickstart}"; then setenv thea_size ${filesize}; fi; fi; '
KICK+='if test -z "${thea_size}"; then if load usb ${thea_dev} 0x48000000 baremetal/roms/kick31.rom; then setenv thea_size ${filesize}; fi; fi; '
# the AXI bus's clock is moved aside while its source is changed, then Emu68 is started
EMU='thea_screen; setexpr.l axi *0x03001500; setexpr xtal ${axi} "&" 0xfcffffff; mw.l 0x03001500 ${xtal}; '
EMU+='setexpr.l pll *0x03001000; setexpr pll ${pll} "&" 0xffff00ff; setexpr pll ${pll} "|" 0x4a00; mw.l 0x03001000 ${pll}; sleep 0.1; mw.l 0x03001500 ${axi}; md.l 0x03001000 1; '
EMU+='setenv fdt_high 0xffffffffffffffff; setenv initrd_high 0xffffffffffffffff; fdt move ${fdtcontroladdr} 0x4fa00000 0x20000; fdt addr 0x4fa00000; fdt resize 4096; booti 0x44000000 0x48000000:${thea_size} 0x4fa00000; setenv fdt_high; setenv initrd_high; '
# what was loaded from the stick has overwritten Linux's kernel, which is then loaded again
STICK='if thea_nand wait; then setenv thea_dev; if test "${thea_taps}" = 2; then '"$FIND"
STICK+='if test -n "${thea_dev}"; then thea_screen on; '"$KICK"'if test -n "${thea_size}"; then '"$EMU"
STICK+='else echo No Kickstart on the stick.; fi; thea_nand load 64; fi; usb stop; fi; fi; '
BOOTCMD='echo SRAMCHK; md.l 0x24ff0 4; md.l 0x25000 4; md.l 0x26000 4; md.l 0x27000 4; thea_nand id; '"$POWER"
BOOTCMD+='if thea_nand load 64; then '"$STICK"
BOOTCMD+='setenv bootargs "console=ttyS0,115200 console=tty1 earlycon=uart8250,mmio32,0x05000000 loglevel=7 printk.devkmsg=on printk.time=1 iomem=relaxed rdinit=/init"; if thea_nand wait; then booti 0x44000000 0x4c000000:${thea_initrd_size} 0x4fa00000; fi; else thea_nand fail; fi'
# scripts/config writes it with sed, where an & stands for what was matched unless escaped
# U-Boot's shell takes the same if/for syntax: a command it cannot read stops every machine at its prompt
bash -n -c "$BOOTCMD" || { echo "the boot command does not parse"; exit 1; }
BOOTCMD_SED=$(printf '%s' "$BOOTCMD" | sed 's/&/\\&/g')
# the picture shown before the Amiga starts
python3 -I "$HERE/u-boot/splash/splash.py" "$HERE/u-boot/splash/splash.raw.xz" cmd/thea_splash_data.h
make orangepi_3_defconfig
$C --set-str DEFAULT_DEVICE_TREE sun50i-h6-thea1200 --set-str OF_LIST sun50i-h6-thea1200
$C --disable SUNXI_DRAM_H6_LPDDR3 --enable SUNXI_DRAM_H6_DDR3_1333 --disable TOOLS_MKEFICAPSULE --disable EFI_CAPSULE_ON_DISK
$C --set-val TEXT_BASE 0x4a001000 --disable ENV_IS_IN_FAT --enable FS_EXFAT --enable VIDEO_THEA_H6 --disable VIDEO_LOGO --enable CMD_CACHE --enable ENV_IS_NOWHERE --set-str BOOTCOMMAND "$BOOTCMD_SED" \
  --set-str PREBOOT "mw.l 0x07022000 0x11717777" --set-val BOOTDELAY 1 \
  --enable DEBUG_UART --enable DEBUG_UART_NS16550 --set-val DEBUG_UART_BASE 0x05000000 --set-val DEBUG_UART_CLOCK 24000000 \
  --set-val DEBUG_UART_SHIFT 2 --enable DEBUG_UART_ANNOUNCE \
  --enable HAS_CUSTOM_SYS_INIT_SP_ADDR --set-val CUSTOM_SYS_INIT_SP_ADDR 0x4a400000
# boot0 loads U-Boot from NAND: block 480, spare copy at 496
$C --enable MTD --enable MTD_RAW_NAND --enable NAND_SUNXI --set-val SYS_NAND_PAGE_SIZE 0x800 --set-val SYS_NAND_OOBSIZE 0x80 \
  --set-val SYS_NAND_BLOCK_SIZE 0x20000 --disable SPL_MMC --disable SPL_MMC_SUPPORT --disable SPL_SPI_SUNXI --disable CMD_NAND
make olddefconfig >/dev/null
$C --set-val SYS_NAND_U_BOOT_OFFS 0x3c00000 --set-val SYS_NAND_U_BOOT_OFFS_REDUND 0x3e00000
make olddefconfig >/dev/null
for want in FS_EXFAT VIDEO_THEA_H6 CMD_CACHE CMD_GO; do
  grep -q "^CONFIG_$want=y" .config || { echo "$want is not in this build"; exit 1; }
done
want=$BOOTCMD python3 -I -c 'import os
got = [l for l in open(".config").read().split("\n") if l.startswith("CONFIG_BOOTCOMMAND=")][0].split("=", 1)[1][1:-1]
assert got.replace("\\\"", "\"") == os.environ["want"], "the boot command in the build is not the one asked for: " + got'
make $J
dd if=u-boot-sunxi-with-spl.bin of="$O/u-boot.itb" bs=32768 skip=1 status=none
cp .config "$O/u-boot.config"
# Second pass, the first stage only: with DEBUG_UART its serial driver assumes the wrong register spacing and hangs.
# DRAM stays at 744 MHz. A 924 MHz build (the stock speed) passes a light memory test and then hangs.
$C --disable DEBUG_UART --set-val DRAM_CLK 744
make olddefconfig >/dev/null
make $J spl/sunxi-spl.bin
tools/sunxi-spl-image-builder -p 2048 -o 128 -e 0x20000 -b -s -t h6 -u 1024 -c 80/1024 spl/sunxi-spl.bin "$O/boot0-nand.raw"
# the boot ROM wants the rest of each boot0 page (byte 1168 on) left blank; the tool fills it with random bytes
python3 -I -c 'import sys
p = sys.argv[1]; d = open(p, "rb").read()
open(p, "wb").write(b"".join(d[i:i + 1168] + b"\xff" * (2176 - 1168) for i in range(0, len(d), 2176)))' "$O/boot0-nand.raw"
tools/sunxi-spl-image-builder -p 2048 -o 128 -e 0x20000 -s -t h6 -u 2048 -c 32/1024 -a 0x3c00000 "$O/u-boot.itb" "$O/uboot-nand.raw"
cp spl/sunxi-spl.bin "$O/sunxi-spl.bin"
# for starting a machine over FEL: the same first stage with U-Boot behind it, 32 KB in
[ $(stat -c %s spl/sunxi-spl.bin) -le 32768 ] || { echo "the first stage is larger than 32 KB"; exit 1; }
cp spl/sunxi-spl.bin "$O/u-boot-fel.bin"; truncate -s 32768 "$O/u-boot-fel.bin"
# Third pass, U-Boot for FEL only: with HDMI, so that a machine started from a PC shows its boot loader on the screen.
# The U-Boot for the NAND, above, leaves the screen dark until a double tap.
cp "$O/u-boot.config" .config
make olddefconfig >/dev/null
make $J KCFLAGS=-DTHEA_ALWAYS_SCREEN
dd if=u-boot-sunxi-with-spl.bin bs=32768 skip=1 status=none >> "$O/u-boot-fel.bin"
ls -l "$O"
