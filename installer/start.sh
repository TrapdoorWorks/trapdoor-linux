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
echo "Put the stick in the machine and connect its screen. Then put it in FEL mode:"
echo "hold the FEL button and plug the USB cable into this computer."
printf 'Press Enter when it is ready. '; read -r _
if "$fel" -v -p uboot u-boot-fel.bin write 0x44000000 Image write 0x4c000000 installer.cpio.xz \
     write 0x4fa00000 thea1200.dtb write 0x43100000 uEnv.txt; then
  echo "Started. Carry on at the machine's screen."
else
  echo "It did not start. Is the machine in FEL mode? On Linux you may need: sudo sh start.sh. It also needs libusb-1.0"; exit 1
fi
