@echo off
rem Start the installer on a machine in FEL mode.
cd /d "%~dp0..\boot" || (echo The folder "boot" is missing beside this one. & pause & exit /b 1)
echo GET THE STICK READY for what you plan to do:
echo.
echo BACK UP        Changes nothing on the machine. A few minutes.
echo   On the stick:  a folder called trapdoor, and 600 MB free.
echo   Afterwards:    copy the backup-... files from that folder to your PC.
echo.
echo RESTORE        ERASES the machine, then puts your backup back.
echo   On the stick:  your backup-....raw and .sha256 files in the trapdoor folder.
echo   Only the backup made on this machine is offered.
echo.
echo INSTALL LINUX  ERASES the machine.
echo   On the stick:  the install download unzipped, and another 600 MB free.
echo   It backs the machine up first if the stick has no backup of it.
echo.
echo UPDATE LINUX   Erases nothing. Only for a machine that already runs Trapdoor.
echo   On the stick:  the update download unzipped.
echo.
echo THEN:
echo   1. Put the stick in the machine, with a screen and a mouse, pad or keyboard.
echo      Leave any serial adapter off.
echo   2. With the machine unplugged, hold its FEL button and plug the USB cable
echo      into this PC, then plug in USB-C power.
echo   3. Press a key here. A menu appears on the machine's screen.
echo.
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
