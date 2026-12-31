# Installer

**Installing and restoring erase the whole NAND.** Backup, restore, install and update have been done on one machine.
Going back to the old system after a failed update has been tested on a PC only.

Download `trapdoor-<version>-pc` and `trapdoor-<version>-install` (or `-update`) from a release or a build. The first holds `START-HERE.txt`, the steps for an owner:
`windows` (`start.cmd`, `sunxi-fel.exe`, the driver tool), `linux` (`start.sh`, `sunxi-fel`) and `boot` (what either one
sends) stay together on the PC. The second holds the `trapdoor` folder for an exFAT or FAT32 USB stick.

1. Windows, once per PC: with the machine in FEL mode, run `Drivers\zadig-2.9.exe` and install WinUSB for USB ID
   1F3A EFE8. Linux needs no driver; macOS needs the `sunxi-tools` package.
2. For network login, add your SSH public key to the stick's `trapdoor` folder as `authorized_keys`. Later, on the machine, `sudo thea-addkey` adds one.
   Log in as `ssh guru@<address>`; nobody logs in as root over the network.
3. Put the stick in the machine and connect a screen. Run `windows\start.cmd` or `sh linux/start.sh`, with the machine in FEL mode.
4. Choose from the menu on the screen with the mouse, the gamepad or a keyboard. Nothing is erased until a button has
   been held down on "Yes" for three seconds. Reports go to the screen and to `trapdoor/install.log` on the stick.

To work without the menu (over a serial adapter): an empty file called `ERASE` in the folder says yes in advance, one
called `BACKUP` makes a backup and stops.

## Versions

The image is named for its version (`trapdoor-0.1.0-1a2b3c4.raw`), and the menu offers each one it finds on the stick.
`VERSION` at the top of the repository holds the number; a build adds its commit (`0.1.0+1a2b3c4`), shown on the menu, in
`install.log`, in a backup's `.details`, in `START-HERE.txt` and in `/etc/thea-root` on the installed system. A release is made
by running the **Release** workflow from the Actions tab, which also records its number in `VERSION`.

## What installing writes

Linux comes as one file, `trapdoor-<version>.raw`: the whole NAND, the same kind of file as a backup. The build puts boot0, U-Boot,
the startup image and the Linux file system in it at their usual places, and the installer writes it with the same restore
it uses for backups. Bad blocks on the machine are dealt with while writing: the startup image and Linux move along to the
next good block; boot0 and U-Boot have spare copies.

## The backup

Before an install erases anything, the installer saves the whole NAND to the stick as `trapdoor/backup-<id>.raw`
(570 MB; `<id>` is the SoC's serial number). It already does this on the check-only run. Copy the file somewhere safe: it
is the way back, and it holds that machine's own software, so it is not for sharing. "Back up this machine" always makes a
new one, numbered `-2`, `-3` and so on; none is written over. An install is content with the newest one, after checking
it. Holding Esc or a button stops a backup; nothing is left behind.

Bit errors found on the way are corrected in the file. Pages in a format the tool cannot check (boot0 among them) are
saved as repeated reads agreed, and listed in `backup-<id>.raw.unchecked`. The counts are in `backup-<id>.raw.details`.
On the machine it was tried on, a restored stock system gave 94 repaired pages and 1,536 unchecked ones (boot0 and two
areas the stock system keeps for itself), with the same partition contents as the image that had been restored.

## Another machine's backup

A backup from another THEA1200 can be restored too: put its `.raw` and `.raw.sha256` in the `trapdoor` folder, under the
names they have, and choose "Restore a backup", then "From another machine". They are listed by the end of that machine's
serial number, and the question before erasing says that the backup is from another machine. Move them only between
machines of your own.

## Restoring a whole-chip image

If you have a full-page image of your machine (4096 blocks of 64 pages of 2176 bytes), put it in the `trapdoor` folder
as `stock.raw`, with its SHA-256 in `stock.raw.sha256`. Then choose "Restore a backup" and "The image stock.raw". (A backup
the installer made itself needs none of this: "Restore a backup" lists them.) Every block is read back. Blocks
that are all zeros or all blank in the image are left erased.

If a block is bad on the machine now but the image has data for it, that data moves to a spare pair of blocks: the stock
system finds it by the tags on its pages. Boot0 and the boot package sit at fixed places and exist in several copies, so
there a copy on a bad block is left out. Tried on one machine with 21 pairs moved, 12 of them holding the start of the
boot partition: the stock system started. So did another machine's full image, restored with one pair moved.
boot0 is written last. Once the stock system is back the machine no longer starts in FEL mode by itself.

On the machine it was tried on (stock 1.0.5, five bad blocks) the erase and restore took about ten minutes and the
stock system then started. A serial adapter left connected kept it from starting; disconnect it first.

## Updating

`trapdoor-<version>.update` is one squashfs: the system, the splash and the kernel's startup image. "Update Linux" puts
the new system beside the one on the machine, sharing unchanged files, brings accounts, passwords, SSH keys, `/home` and
`/root` across, and writes the new kernel. Programs added with `apt` are not carried over. If there is not room for both,
nothing is changed. A new system that never comes up gives way to the old one on the next start; a bad kernel would still
need FEL.

## Your Kickstarts and disks

On a machine with the stock system, "Copy my Kickstarts and disks" copies the Kickstarts, disks and
built-in games to `trapdoor/files` on the stick. The NAND is
not written. They are licensed to their owner and not for sharing.

## Bad blocks

The installer finds them itself: the factory marks on the chip, and the table an earlier install left. It keeps a copy of
the list on the stick (`bad-blocks-found.txt`), and the driver stores it on the chip. A marked block is never erased. If
you know of a bad block that carries no mark, add it with `--bad <file>` (numbers, one each).

The marks have been checked on two units. If yours reports more than 80 bad blocks, the installer stops.

## If it stops

boot0 is erased first and written last. A machine whose install stopped part-way has no boot0 and starts in FEL mode, so
you can run the installer again.

| File | What it is |
|---|---|
| `start.cmd`, `start.sh` | start the installer over FEL from a PC |
| `uenv.sh` | writes the settings U-Boot needs for that, in each build |
| `START-HERE.txt` | the owner's steps, packed with the version filled in |
| `THIRD-PARTY.txt` | licence notes for what the build packs from others (Zadig, sunxi-fel) |
| `init` | the installer ramdisk's script |
| `thea-install.c` | erases and writes the NAND |
| `thea-menu.c` | the menu and progress screens |
| `scene.raw.xz` | the picture they are drawn on |
| `zadig.png` | what to choose in Zadig |
| `test.sh` | runs `thea-install` against a file that stands in for the chip |

Still to come: one guided program on the PC.
