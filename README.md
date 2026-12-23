# trapdoor-linux

A small Linux system for the THEA1200 computer (Allwinner H6, 512 MB RAM, 512 MB NAND), built to run an Amiga emulator and to be usable as a Linux machine.

**Status: early.** [Releases](../../releases) are published, but they have been tried on very few machines, installing needs the case open, and the [checklist](docs/release-checklist.md) still has open items. Keep your backup.

![The installer menu on the machine's screen: back up, restore, update, install, copy your Kickstarts and disks](docs/menu.png)

*The installer's menu, as it appears on the machine's screen.*

This is an independent project. It is not made or endorsed by the maker of the THEA1200 or by any owner of the Amiga or Commodore names.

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
