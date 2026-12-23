#!/bin/sh
# What U-Boot is told when the installer is loaded over FEL. It holds the ramdisk's size, so it is made with each build.
#   usage: installer/uenv.sh <folder with installer.cpio.xz>
set -e
size=$(wc -c < "$1/installer.cpio.xz")
printf '#=uEnv\nstderr=serial,vidconsole\nstdin=serial\nstdout=serial,vidconsole\nbootcmd=mw.l 0x07022000 0x11717777; booti 0x44000000 0x4c000000:0x%x 0x4fa00000\n' $size > "$1/uEnv.txt"
