#!/bin/sh
# Start the installer on a machine in FEL mode (Linux and macOS): sh start.sh
# Uses the sunxi-fel in this folder on a 64-bit PC with Linux, or else one that is installed (package sunxi-tools).
here=$(cd "$(dirname "$0")" && pwd) || exit 1
cd "$here/../boot" || { echo "the folder 'boot' is missing beside this one"; exit 1; }
fel=sunxi-fel
if [ "$(uname -sm)" = "Linux x86_64" ] && [ -f "$here/sunxi-fel" ]; then
  chmod +x "$here/sunxi-fel" 2>/dev/null
  fel=$here/sunxi-fel
fi
command -v "$fel" >/dev/null || { echo "install sunxi-tools first"; exit 1; }
cat <<'TEXT'
GET THE STICK READY for what you plan to do:

BACK UP        Changes nothing on the machine. A few minutes.
  On the stick:  a folder called trapdoor, and 600 MB free.
  Afterwards:    copy the backup-... files from that folder to your PC.

RESTORE        ERASES the machine, then puts your backup back.
  On the stick:  your backup-....raw and .sha256 files in the trapdoor folder.
  Only the backup made on this machine is offered.

INSTALL LINUX  ERASES the machine.
  On the stick:  the install download unzipped, and another 600 MB free.
  It backs the machine up first if the stick has no backup of it.

UPDATE LINUX   Erases nothing. Only for a machine that already runs Trapdoor.
  On the stick:  the update download unzipped.

THEN:
  1. Put the stick in the machine, with a screen and a mouse, pad or keyboard.
     Leave any serial adapter off.
  2. With the machine unplugged, hold its FEL button and plug the USB cable
     into this computer, then plug in USB-C power.
  3. Press Enter here. A menu appears on the machine's screen.

TEXT
printf 'Press Enter when it is ready. '; read -r _
if "$fel" -v -p uboot u-boot-fel.bin write 0x44000000 Image write 0x4c000000 installer.cpio.xz \
     write 0x4fa00000 thea1200.dtb write 0x43100000 uEnv.txt; then
  echo "Started. Carry on at the machine's screen."
else
  echo "It did not start. Is the machine in FEL mode? On Linux you may need: sudo sh start.sh. It also needs libusb-1.0"; exit 1
fi
