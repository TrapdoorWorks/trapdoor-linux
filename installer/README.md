# Installer

**It erases the whole NAND.** The backup, restoring a whole-chip image and the check-only run have been done on one
machine. **Installing Linux has not been run yet.**

You need a PC with Python and `sunxi-fel` (from sunxi-tools), a USB cable to the machine's OTG port, a FAT32 or exFAT USB
stick, and the files the CI build packs as `system`.

1. `python installer/pc.py stick <system dir> <stick> --key id.pub`
2. Connect a screen, put the stick in the machine, put it in FEL mode, then `python installer/pc.py boot <system dir>`.
3. Choose from the menu on the screen with the mouse, the gamepad or a keyboard. Nothing is erased until a button has
   been held down on "Yes" for three seconds. Reports go to the screen and to `trapdoor/install.log` on the stick.

**The menu has been tested on a PC only**, not yet on a machine.

To work without the menu (over a serial adapter), add `--erase` in step 1: the stick then holds the go-ahead in advance.

## The backup

Before an install erases anything, the installer saves the whole NAND to the stick as `trapdoor/backup-<id>.raw`
(570 MB; `<id>` is the SoC's serial number). It already does this on the check-only run. Copy the file somewhere safe: it
is the way back, and it holds that machine's own software, so it is not for sharing. A backup already on the stick is
checked and kept, never replaced. To take only a backup: `python installer/pc.py stick <system dir> <stick> --backup`.

Bit errors found on the way are corrected in the file. Pages in a format the tool cannot check (boot0 among them) are
saved as repeated reads agreed, and listed in `backup-<id>.raw.unchecked`. The counts are in `backup-<id>.raw.details`.
On the machine it was tried on, a restored stock system gave 94 repaired pages and 1,536 unchecked ones (boot0 and two
areas the stock system keeps for itself), with the same partition contents as the image that had been restored.

## Restoring a whole-chip image

If you have a full-page image of your machine (4096 blocks of 64 pages of 2176 bytes), the installer writes it back:

    python installer/pc.py stick <system dir> <stick> --restore <image>

Then step 2, and "Restore the image stock.raw". (A backup the installer made itself needs none of this: the menu
offers "Restore your backup".) Every block is read back. Blocks that are all
zeros or all blank in the image are left erased.

If a block is bad on the machine now but the image has data for it, that data moves to a spare pair of blocks: the stock
system finds it by the tags on its pages. Boot0 and the boot package sit at fixed places and exist in several copies, so
there a copy on a bad block is left out. Tried on one machine with 21 pairs moved, 12 of them holding the start of the
boot partition: the stock system started. So did another machine's full image, restored with one pair moved.
boot0 is written last. Once the stock system is back the machine no longer starts in FEL mode by itself.

On the machine it was tried on (stock 1.0.5, five bad blocks) the erase and restore took about ten minutes and the
stock system then started. A serial adapter left connected kept it from starting; disconnect it first.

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
| `pc.py` | fills the stick and starts the installer over FEL |
| `init` | the installer ramdisk's script |
| `thea-install.c` | erases and writes the NAND |
| `thea-menu.c` | the menu on the screen |
| `test.sh` | runs `thea-install` against a file that stands in for the chip |

Still to come: one guided program on the PC.
