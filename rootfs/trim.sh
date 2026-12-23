#!/bin/sh
# Take out of the finished tree what this machine has no use for: the NAND is small.
# Runs in the chroot, from finish.sh (THEA_TRIM=0 leaves it for later). A package upgrade can bring some of this back.
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin

# character set converters: keep Unicode, Western European and the DOS code pages
G=/usr/lib/aarch64-linux-gnu/gconv
for f in "$G"/*.so; do
  case ${f##*/} in
    UTF-*|UNICODE.so|ISO8859-1.so|ISO8859-15.so|IBM437.so|IBM850.so|CP1252.so) ;;
    *) rm -f "$f" ;;
  esac
done
iconvconfig

# the hardware database: vendor and model names, and fixes for hardware this machine does not have.
# Keyboards, mice and controllers are recognised without it.
rm -rf /usr/lib/udev/hwdb.d /usr/lib/udev/hwdb.bin

# PowerPC accelerator emulation, more than this processor can do
rm -f /usr/lib/aarch64-linux-gnu/amiberry/qemu-uae.so

# country and language name lists. Only the files: removing the package would leave apt with a broken dependency
rm -rf /usr/share/iso-codes /usr/share/xml/iso-codes

rm -f /trim.sh
echo "trim: done"
