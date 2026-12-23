#!/bin/bash
# Build a trimmed kernel config for the THEA1200 (Allwinner H6) from an empty arm64 configuration.
# usage (normally run by build.sh):  config.sh <patched linux source> <build dir>
#
# Everything the board needs to find its USB root drive and to open the serial/network gadget is built in (=y);
# the rest (display, GPU, thermal sensor, USB Ethernet) is a module that lives in the root image and loads after the
# switch to the USB root. Modules must come from this same build: Debian's modules do not load into this kernel.
# The point is a raw arm64 Image that fits, with the ramdisk, in the 16 MiB NAND boot partition (stock: 9.5 MB + 2.8 MB).
set -e
S=$1; B=$2; mkdir -p "$B"
export ARCH=arm64
make -C "$S" O="$B" allnoconfig >/dev/null
C="$S/scripts/config --file $B/.config"
y() { for o in "$@"; do $C --enable $o; done; }
m() { for o in "$@"; do $C --module $o; done; }
n() { for o in "$@"; do $C --disable $o; done; }

# platform: SoC, timers, interrupt controller, clocks, pins, power domains
y ARCH_SUNXI SMP ARM64_4K_PAGES ARM_PSCI_FW OF COMMON_CLK GPIOLIB PINCTRL RESET_CONTROLLER PM
y PINCTRL_SUN50I_H6 PINCTRL_SUN50I_H6_R SUN50I_H6_CCU SUN50I_H6_R_CCU SUNXI_SRAM MFD_SYSCON ARM_ARCH_TIMER
y REGULATOR REGULATOR_FIXED_VOLTAGE GPIO_SYSFS
# console, tty, serial
y PRINTK TTY SERIAL_8250 SERIAL_8250_CONSOLE SERIAL_8250_DW SERIAL_OF_PLATFORM SERIAL_EARLYCON UNIX98_PTYS MAGIC_SYSRQ
y PRINTK_TIME DEVMEM
n STRICT_DEVMEM IO_STRICT_DEVMEM
# generic kernel features
y BLK_DEV_INITRD RD_GZIP RD_XZ BINFMT_ELF BINFMT_SCRIPT MODULES MODULE_UNLOAD PROC_FS SYSFS TMPFS DEVTMPFS KEXEC
y MULTIUSER FUTEX EPOLL EVENTFD SIGNALFD TIMERFD SHMEM POSIX_TIMERS HIGH_RES_TIMERS NO_HZ_IDLE CC_OPTIMIZE_FOR_SIZE
y PREEMPT_VOLUNTARY HZ_250 PM_SLEEP SUSPEND   # kexec on arm64 needs PM_SLEEP_SMP
n MODULE_SIG MODULE_COMPRESS_NONE
# storage: USB mass storage, SCSI disk, loop, filesystems
y BLOCK BLK_DEV BLK_DEV_LOOP SCSI BLK_DEV_SD EXT4_FS EXT4_USE_FOR_EXT2 FAT_FS VFAT_FS MSDOS_FS NLS NLS_CODEPAGE_437 NLS_ISO8859_1 NLS_UTF8
# USB host (xHCI/DWC3 on the rear ports, EHCI/OHCI, MUSB for the OTG port) and PHYs
y USB_SUPPORT USB USB_XHCI_HCD USB_EHCI_HCD USB_EHCI_HCD_PLATFORM USB_OHCI_HCD USB_OHCI_HCD_PLATFORM
y USB_STORAGE USB_UAS USB_DWC3_HOST USB_MUSB_HDRC USB_MUSB_DUAL_ROLE
y GENERIC_PHY USB_PHY NOP_USB_XCEIV
# the board's USB sockets sit behind a hub on the USB 3 controller; as built-in drivers (controller started at 0.14 s) the hub never finished
# its high-speed handshake, with the drivers as modules loaded by the ramdisk (as Debian does) it works
m USB_MUSB_SUNXI USB_XHCI_PLATFORM USB_DWC3 USB_DWC3_OF_SIMPLE PHY_SUN4I_USB PHY_SUN50I_USB3
# options Debian has that the first trimmed build lacked (the USB hub failed to enumerate; bisecting which one matters)
# KEEP THESE ON: with DYNAMIC_DEBUG/DEBUG_FS off, the USB hub behind the USB 3 port fails to enumerate
# (connect-debounce failed at ~3.3 s, 5 boots out of 5); with them on it enumerates at 0.85 s (4 out of 4).
# They change no register, only code size and the timing of every dev_dbg call, so this looks like a startup race.
# Cost: about 0.7 MB. It also lets the boot line turn on USB debug messages with dyndbg=.
y DYNAMIC_DEBUG DEBUG_FS
y USB_DWC3_DUAL_ROLE USB_DWC3_ULPI USB_ULPI_BUS PM_GENERIC_DOMAINS PM_GENERIC_DOMAINS_OF USB_ANNOUNCE_NEW_DEVICES
m USB_ONBOARD_DEV USB_CONN_GPIO EXTCON_USB_GPIO
# USB gadget on the OTG port: serial console and network over the same cable (configfs), plus g_serial as a module
y USB_GADGET USB_CONFIGFS USB_CONFIGFS_ACM USB_CONFIGFS_NCM CONFIGFS_FS USB_LIBCOMPOSITE
m USB_G_SERIAL
# networking: enough for the gadget link, DHCP (raw sockets) and SSH
y NET INET UNIX PACKET NETDEVICES
m USB_USBNET USB_NET_CDCETHER USB_NET_CDC_NCM USB_RTL8152 USB_NET_AX88179_178A USB_NET_SMSC75XX USB_NET_SMSC95XX USB_LAN78XX
# everything below is a module, loaded from the root image
y THERMAL THERMAL_OF NVMEM
m SUN8I_THERMAL NVMEM_SUNXI_SID LEDS_GPIO INPUT_EVDEV
m DRM DRM_SUN4I DRM_SUN8I_DW_HDMI DRM_SUN8I_MIXER DRM_PANFROST DRM_DISPLAY_CONNECTOR DRM_KMS_HELPER
# sound over HDMI
# screen mode. The boot options are compiled in (and replace the bootloader's) because those live in the bootloader package
$C --set-str CMDLINE "console=ttyS0,115200 console=tty1 earlycon=uart8250,mmio32,0x05000000 loglevel=7 printk.devkmsg=on printk.time=1 iomem=relaxed rdinit=/init video=HDMI-A-1:1920x1080@60"
y CMDLINE_FORCE
# (patches/ raises the largest page block for a 1920x1080 console and gives the display a mouse pointer layer)
y DMADEVICES; m DMA_SUN6I      # sound moves its data through the SoC's DMA controller
m SOUND SND SND_SOC SND_SUN4I_I2S SND_SIMPLE_CARD DRM_DW_HDMI_I2S_AUDIO
m SND_SEQUENCER       # Amiberry looks for MIDI devices, and ALSA complains where there is no sequencer
# text console on HDMI (console=tty0): virtual terminal, framebuffer console and the DRM fbdev emulation
y VT VT_CONSOLE CONSOLE_TRANSLATIONS FB FRAMEBUFFER_CONSOLE DRM_FBDEV_EMULATION FONT_SUPPORT FONTS FONT_8x16
y LEDS_CLASS NEW_LEDS INPUT INPUT_KEYBOARD HID_SUPPORT HID HID_GENERIC USB_HID
y RTC_CLASS RTC_DRV_SUN6I   # the RTC block also provides the 32 kHz clock the USB3 controller (dwc3) needs as its suspend clock
y USB_ROLE_SWITCH EXTCON LIBCRC32C CRC32C NLS_ASCII USB_UAS
m KEYBOARD_GPIO
# read-only compressed root on the NAND : squashfs (xz) with an overlay on top, both modules so the
# kernel image stays as it is; the ramdisk loads them together with thea_nand_blk before it mounts the root
m SQUASHFS OVERLAY_FS
m EXFAT_FS            # large USB drives
y SUN50I_IOMMU        # the display draws from scattered memory (boot/make_dts.py leaves the IOMMU enabled)
y SQUASHFS_XZ SQUASHFS_ZLIB

# writable area of the NAND: MTD, UBI and UBIFS, as modules
y MISC_FILESYSTEMS
m MTD MTD_UBI UBIFS_FS
# UBIFS with LZO only: nothing on this file system is zlib or zstd compressed
y UBIFS_FS_ADVANCED_COMPR
n UBIFS_FS_ZLIB UBIFS_FS_ZSTD

# the SoC's true random generator, so that each machine seeds itself (no seed from the boot loader)
y CRYPTO_HW CRYPTO_DEV_ALLWINNER CRYPTO_DEV_SUN8I_CE CRYPTO_DEV_SUN8I_CE_TRNG HW_RANDOM

make -C "$S" O="$B" olddefconfig >/dev/null
# report what did not survive the dependency check
bad=0
for o in CRYPTO_DEV_SUN8I_CE_TRNG HW_RANDOM RTC_DRV_SUN6I HID_SUPPORT USB_HID USB_ROLE_SWITCH USB_UAS VT_CONSOLE FRAMEBUFFER_CONSOLE DRM_FBDEV_EMULATION ARCH_SUNXI SERIAL_8250_DW PINCTRL_SUN50I_H6 SUN50I_H6_CCU BLK_DEV_LOOP EXT4_FS VFAT_FS USB_DWC3_DUAL_ROLE USB_MUSB_HDRC USB_CONFIGFS_NCM USB_STORAGE REGULATOR_FIXED_VOLTAGE SUNXI_SRAM INET PACKET KEXEC; do
  v=$(grep "^CONFIG_$o=" "$B/.config" | cut -d= -f2); [ "$v" = y ] || { echo "NOT BUILT IN: $o (${v:-unset})"; bad=1; }
done
for o in USB_MUSB_SUNXI USB_XHCI_PLATFORM USB_DWC3 PHY_SUN4I_USB PHY_SUN50I_USB3 DRM_SUN4I DRM_PANFROST SUN8I_THERMAL USB_RTL8152 USB_G_SERIAL; do
  v=$(grep "^CONFIG_$o=" "$B/.config" | cut -d= -f2); [ "$v" = m ] || { echo "NOT A MODULE: $o (${v:-unset})"; bad=1; }
done
echo "config written to $B/.config; checks failed: $bad"; exit 0
