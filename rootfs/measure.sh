#!/bin/sh
# How much of the NAND a root tree takes: a UBIFS image with the machine's block sizes and compression. Needs mtd-utils.
# usage: rootfs/measure.sh <tree> <label>
set -e
img=$(mktemp)
mkfs.ubifs -r "$1" -m 2048 -e 126976 -c 3575 -x lzo -o "$img"
echo "$2: unpacked $(du -sm "$1" | cut -f1) MB, on the NAND $(( $(stat -c %s "$img") / 1000000 )) MB"
rm -f "$img"
