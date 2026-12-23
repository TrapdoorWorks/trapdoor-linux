# Installer

**Not yet run on a machine.** It erases the whole NAND. There is no backup step and no way back to the stock system from
here: keep your own copy first if you want one.

You need a PC with Python and `sunxi-fel` (from sunxi-tools), a USB cable to the machine's OTG port, a FAT32 or exFAT USB
stick, and the files the CI build packs as `system`.

1. `python installer/pc.py stick <system dir> <stick> --key id.pub`
2. Put the stick in the machine, put it in FEL mode, then `python installer/pc.py boot <system dir>`.
   This only checks. The result is on the screen and in `trapdoor/install.log` on the stick.
3. If it is in order, run step 1 again with `--erase` added, and step 2 again.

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
| `test.sh` | runs `thea-install` against a file that stands in for the chip |

Still to come: a backup of the NAND and going back to stock.
