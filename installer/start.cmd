@echo off
rem Start the installer on a machine in FEL mode. Needs sunxi-fel.exe in this folder (or on the PATH).
cd /d "%~dp0"
echo Put the stick in the machine and connect its screen. Then put it in FEL mode:
echo hold the FEL button and plug the USB cable into this PC.
echo (First time on this PC? Run zadig-2.9.exe now and install WinUSB for USB ID 1F3A EFE8.)
pause
sunxi-fel -v -p uboot u-boot-fel.bin write 0x44000000 Image write 0x4c000000 installer.cpio.xz write 0x4fa00000 thea1200.dtb write 0x43100000 uEnv.txt
if errorlevel 1 (
  echo.
  echo It did not start. Is sunxi-fel.exe here, and is the machine in FEL mode?
) else (
  echo.
  echo Started. Carry on at the machine's screen.
)
pause
