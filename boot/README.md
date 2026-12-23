# Boot

`build.sh` builds the boot chain: BL31, U-Boot and the first stage (boot0), with the last two also as NAND page images. It only builds; nothing here writes to a machine.

    boot/build.sh [work dir]        results in <work dir>/boot/out

| Part | What it is |
|---|---|
| `tf-a/` | BL31 patch |
| `u-boot/` | patches, and the NAND, lights and button code |
| `make_dts.py` | turns the Orange Pi 3 device tree into this board's (run by `kernel/build.sh`) |

## Known problems

- BL31 and the boot command still print debug output.

## Not here yet

The startup ramdisk, the splash screen and the tool that writes the chain to the NAND.
