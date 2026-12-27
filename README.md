# trapdoor-linux

A small Linux system for the THEA1200 computer (Allwinner H6, 512 MB RAM, 512 MB NAND), built to run an Amiga emulator and to be usable as a Linux machine.

**Status: early.** [Releases](../../releases) are published, but they have been tried on very few machines, installing needs the case open, and the [checklist](docs/release-checklist.md) still has open items. Keep your backup.

![The installer menu on the machine's screen: back up, restore, update, install, copy your Kickstarts and disks](docs/menu.png)

*The installer's menu, as it appears on the machine's screen.*

This is an independent project. It is not made or endorsed by the maker of the THEA1200 or by any owner of the Amiga or Commodore names.

## Two taps for bare metal

One tap of the power button starts Linux. Two taps, with a USB stick in that is set up for [BareMetal1200](https://github.com/TrapdoorWorks/BareMetal1200), start the Amiga straight on the hardware, without Linux. Without such a stick, two taps start Linux as well. The stick holds:

| File | |
|---|---|
| `baremetal/bin/Emu68.img` | BareMetal1200's Amiga |
| `baremetal/configs/default.txt`, `baremetal/configs/<name>.cfg` | optional: the configuration to start; its `kickstart=` line names the ROM, relative to `baremetal/` |
| `baremetal/roms/kick31.rom` | your Kickstart, if no configuration names one |

The boot loader is only written by an install or a restore. `thea-update` leaves it as it is, so a machine that already runs Trapdoor Linux gets the double tap by installing again.

## Layout

| Folder | What goes in it |
|---|---|
| `kernel/` | kernel configuration, patches, the NAND driver |
| `boot/` | boot loader, device tree, startup ramdisk |
| `rootfs/` | how the Debian system is built, and its services |
| `tools/` | programs that run on the machine |
| `splash/` | the picture shown at startup and the program that zooms into it |
| `installer/` | backup, restore, install and update, started from a PC |
| `docs/` | user and developer documentation |

## Building

`.github/workflows/build.yml` builds the boot chain, kernel, root file system, startup ramdisk and the downloads on every push to `main` that changes more than documents, and keeps the results with the run for 14 days. The kernel and boot chain are rebuilt only when their sources change. `release.yml` is run by hand from the Actions tab: it builds, tags and publishes. Each folder's README says how to run its part yourself.

## What is never in this repository

Kickstart ROMs, stock firmware and NAND dumps. You supply your own Kickstart ROMs. The startup and installer pictures are this project's own drawings, but they show a Commodore badge and A1200 lettering, which belong to their owners.

## Licence

MIT for this project's own files (see `LICENSE`). Parts derived from Linux or U-Boot keep their GPL-2.0 licence and say so in the file.
