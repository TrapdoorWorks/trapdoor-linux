#!/bin/sh
# Put the kernel's modules into a root tree (/lib is /usr/lib).   usage: rootfs/add-modules.sh <tree> <kernel output>
set -e
[ $# = 2 ] && [ -d "$2/modroot/lib/modules" ] || { echo "usage: add-modules.sh <tree> <kernel/build.sh's out>"; exit 2; }
mkdir -p "$1/usr/lib"
rm -rf "$1/usr/lib/modules"; cp -r "$2/modroot/lib/modules" "$1/usr/lib/"
rm -f "$1"/usr/lib/modules/*/build "$1"/usr/lib/modules/*/source
