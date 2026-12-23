# Boot

`build.sh` builds the boot chain: BL31, U-Boot and the first stage (boot0), with the last two also as NAND page images. It only builds; nothing here writes to a machine.

    boot/build.sh [work dir]        results in <work dir>/boot/out

| Part | What it is |
|---|---|
| `tf-a/` | BL31 patch |
| `u-boot/` | patches, and the NAND, lights and button code |
| `pack.py` | packs kernel, ramdisk and device tree into the startup image (`boot.stream`) |
| `ramdisk/` | the startup ramdisk |
| `make_dts.py` | turns the Orange Pi 3 device tree into this board's (run by `kernel/build.sh`) |

## Known problems

- BL31 and the boot command still print debug output.

## Elsewhere

The splash screen is in `splash/`. The tool that writes the startup image and the chain to the NAND is `installer/thea-install.c`.
