# Installer

**Not yet run on a machine.** It erases the whole NAND. There is no backup step and no way back to the stock system from
here: keep your own copy first if you want one.

**For one machine only, so far.** The NAND driver has that machine's bad blocks built in.

You need a PC with Python and `sunxi-fel` (from sunxi-tools), a USB cable to the machine's OTG port, a FAT32 or exFAT USB
stick, and the files the CI build packs as `system`.

1. Write your machine's bad blocks to a text file, one number each. Blocks in this list are never erased or written; a bad
   block that is missing from it can lose its factory mark. There is no tool to find them yet.
2. `python installer/pc.py stick <system dir> <stick> --bad bad.txt --key id.pub`
3. Put the stick in the machine, put it in FEL mode, then `python installer/pc.py boot <system dir>`.
   This only checks. The result is on the screen and in `trapdoor/install.log` on the stick.
4. If it is in order, run step 2 again with `--erase` added, and step 3 again.

boot0 is erased first and written last. A machine whose install stopped part-way has no boot0 and starts in FEL mode, so
you can run the installer again.

| File | What it is |
|---|---|
| `pc.py` | fills the stick and starts the installer over FEL |
| `init` | the installer ramdisk's script |
| `thea-install.c` | erases and writes the NAND |
| `test.sh` | runs `thea-install` against a file that stands in for the chip |

Still to come: a backup of the NAND, finding the bad blocks, and going back to stock.
