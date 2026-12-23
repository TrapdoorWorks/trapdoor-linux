# U-Boot

For U-Boot v2026.10. U-Boot is GPL-2.0 and these changes keep that licence.

- `0001-thea1200-build.patch`: adds the device tree and the `thea_nand` command to the build
- `0002-spl-nand-4-user-bytes.patch`: only for the first stage (boot0); 4 user bytes per ECC step, as the image tool writes them
- `new/`: the files the first patch refers to, to be copied into the U-Boot tree

The configuration and the build script are not here yet.
