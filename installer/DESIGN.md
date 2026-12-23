# Installer design: something an owner can run with confidence

Status: a design. Most of it is not built. What exists today is described in [README.md](README.md).

## Who it is for

Someone who owns the machine, can follow pictures and take a case off, and does not want to use a command line.
They have a PC, a USB stick and a USB-A to USB-A cable.

Two steps are unavoidable: **taking the case off** and **starting the machine in FEL mode**. Everything after that
should be simple, and at no point should they think they may have bricked it.

## The promise

**You can always get back to FEL mode.** It is part of the SoC, so nothing written to the NAND can remove it. With the
case open, the FEL button works whatever state the NAND is in.

This covers software. It does not cover damage done while opening the case.

## Rules

1. **No backup, no erase.** Their own machine is saved to the stick (or PC) and verified before anything can be erased.
2. **Check everything first, change nothing until they agree.** One plain summary, one confirmation.
3. **One program, one window.** It finds the stick and the board by itself and says so. No paths, no commands, no
   files to create.
4. **Every failure ends with what to do next.**
5. **"Put it back how it was"** is as easy to find as "Install".
6. **The case goes back on last**, after the machine has started on its own.
7. **No screen, serial adapter or network is needed.** Lights and the PC program say what is happening.

## What the owner sees

1. Start the program on the PC. It shows what is needed, with pictures.
2. Open the case, connect the cable, start in FEL mode. The program says "found your machine".
3. Put in the stick. "Found your stick", and whether it has room.
4. Backup. A progress bar, then "your backup is saved and checked", with where it is and a request to copy it
   somewhere safe.
5. Summary: what will be installed, what will be erased, that the backup can put it back. They type a word to agree.
6. Install. "Do not unplug" until it is done.
7. Unplug, plug in, press the power button. The program asks whether it started. If not, it leads back to step 2 and
   offers to try again or to restore.
8. Close the case.

## Lights

The machine may have no monitor attached, so the floppy light carries the state.

| Floppy light | Meaning |
|---|---|
| blinking | working: do not unplug |
| solid | finished: safe to unplug |
| a distinct repeated pattern (to be chosen) | stopped: read the message on the PC or the stick |

## Messages

A short result file in plain words is written to the stick, apart from the detailed log. For example:
"Your machine has 5 bad blocks, which is normal. The backup is complete. Nothing has been changed."

## What has to be built

| Piece | Today |
|---|---|
| NAND backup, verified | proven on one machine |
| Restore of a whole-chip image | proven on one machine |
| Starting it from the PC | `start.cmd` or `start.sh`; `sunxi-fel` is not packed with the build yet |
| Confirmation on the PC | an `ERASE` file on the stick, and a second run |
| Light patterns | only "solid" after a finished install or restore |
| Fitting a backup around blocks that are bad now | proven on one machine with 21 pairs moved |
| Plain result file | only a log |
| Windows USB driver for FEL | the owner has to install it themselves |
| Photos for the case and FEL button | none |

## Open questions

- Can the installer report progress to the PC over the same USB cable? That would remove the stick from the middle of
  the process. Not tried: the port has only been seen working in FEL mode from our side.
- How the Windows driver is installed with the fewest clicks.
- Where the backup should live by default, given its size (about 570 MB).
- Backups hold the stock software of that one machine. The program should say it is theirs and not for sharing.

## The menu, and the owner's own files

The installer's menu is on the machine's own screen (`thea-menu`): back up, restore, install, finished. It is driven by the
mouse or gamepad the machine comes with, or a keyboard, and anything that erases needs a button held down. Written and
tested on a PC; not yet tried on a machine.

Still to add:

- **Copy this machine's files to the stick** (Kickstart ROMs, the system and work disk images in `resources.bod`): offered
  after a backup, and from the menu for any backup file. Into a folder of their own. A failure leaves the backup good.
- **After installing Linux, offer to put those files into Amiberry**, with a configuration that uses them.
- A progress bar and the time left.

These files are only ever copied from an owner's machine to the owner's stick. They never go into this repository, its
builds or anything handed out.

## Order of work

1. Try the menu on a machine.
2. Copying the owner's files, and putting them into Amiberry.
3. Lights and the result file.
4. Pictures and a written guide.
