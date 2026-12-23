# trapdoor-linux

A small Linux system for the THEA1200 computer (Allwinner H6, 512 MB RAM, 512 MB NAND), built to run an Amiga emulator and to be usable as a Linux machine.

**Status: not ready for anyone to install.** This repository is being filled as each part proves itself on real hardware. There is no release yet.

This is an independent project. It is not made or endorsed by the maker of the THEA1200 or by any owner of the Amiga or Commodore names.

## Layout

| Folder | What goes in it |
|---|---|
| `kernel/` | kernel configuration, patches, the NAND driver |
| `boot/` | boot loader, device tree, startup ramdisk |
| `rootfs/` | how the Debian system is built, and its services |
| `tools/` | programs that run on the machine |
| `installer/` | backup, install and restore, run from a PC |
| `docs/` | user and developer documentation |

## Building

`.github/workflows/build.yml` builds the boot chain, kernel, root file system and startup ramdisk on every push, and keeps the results with the run for 14 days. The kernel and boot chain are rebuilt only when their sources change. Each folder's README says how to run its part yourself.

## What is never in this repository

Kickstart ROMs, stock firmware, NAND dumps and other people's artwork. You supply your own Kickstart ROMs.

## Licence

MIT for this project's own files (see `LICENSE`). Parts derived from Linux or U-Boot keep their GPL-2.0 licence and say so in the file.
