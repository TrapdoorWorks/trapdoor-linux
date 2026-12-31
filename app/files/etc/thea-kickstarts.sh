# Amiberry looks for Kickstarts in one folder (rom_path) and they may be in two on the stick, so this makes a folder of links
# to them, in memory: stock's THEA1200/Kickstarts, then Amiga/roms, whose files win where a name is in both.
# Run at each start, and by "amiga" before Amiberry, for files put there since.
S=${THEA_STICK:-/mnt/usb} K=${THEA_KICKSTARTS:-/run/kickstarts}
mkdir -p "$K" 2>/dev/null
[ -w "$K" ] || exit 0
find "$K" -type l -exec rm -f {} +
for d in "$S/THEA1200/Kickstarts" "$S/Amiga/roms"; do
  for f in "$d"/*; do [ -f "$f" ] && ln -sf "$f" "$K/${f##*/}"; done
done
exit 0
