@echo off
rem Start the installer on a machine in FEL mode.
cd /d "%~dp0..\boot" || (echo The folder "boot" is missing beside this one. & pause & exit /b 1)
echo Put the stick in the machine and connect its screen. Then put it in FEL mode:
echo hold the FEL button and plug the USB cable into this PC.
echo (First time on this PC? Run Drivers\zadig-2.9.exe now and install WinUSB for USB ID 1F3A EFE8. See Drivers\zadig.png.)
pause
"%~dp0sunxi-fel.exe" -v -p uboot u-boot-fel.bin write 0x44000000 Image write 0x4c000000 installer.cpio.xz write 0x4fa00000 thea1200.dtb write 0x43100000 uEnv.txt
if errorlevel 1 (
  echo.
  echo It did not start. Is sunxi-fel.exe here, and is the machine in FEL mode?
) else (
  echo.
  echo Started. Carry on at the machine's screen.
)
pause
