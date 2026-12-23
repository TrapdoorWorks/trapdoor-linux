#!/bin/sh
# Start the installer on a machine in FEL mode (Linux and macOS): sh start.sh
# Uses the sunxi-fel in this folder, or one that is installed (package sunxi-tools).
cd "$(dirname "$0")" || exit 1
if [ -f ./sunxi-fel ]; then chmod +x ./sunxi-fel 2>/dev/null; fel=./sunxi-fel; else fel=sunxi-fel; fi
command -v $fel >/dev/null || { echo "sunxi-fel is not installed and not in this folder"; exit 1; }
echo "Put the stick in the machine and connect its screen. Then put it in FEL mode:"
echo "hold the FEL button and plug the USB cable into this computer."
printf 'Press Enter when it is ready. '; read -r _
if $fel -v -p uboot u-boot-fel.bin write 0x44000000 Image write 0x4c000000 installer.cpio.xz \
     write 0x4fa00000 thea1200.dtb write 0x43100000 uEnv.txt; then
  echo "Started. Carry on at the machine's screen."
else
  echo "It did not start. Is the machine in FEL mode? On Linux you may need: sudo sh start.sh"; exit 1
fi
