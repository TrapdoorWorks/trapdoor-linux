# U-Boot

For U-Boot v2026.10. U-Boot is GPL-2.0 and these changes keep that licence.

- `0001-thea1200-build.patch`: adds the device tree and the `thea_nand` command to the build
- `0002-spl-nand-4-user-bytes.patch`: only for the first stage (boot0); 4 user bytes per ECC step, as the image tool writes them
- `0003-h6-hdmi.patch`: the HDMI driver (`new/drivers/video/thea_h6_video.c`), 1280x720. In the U-Boot for the NAND it
  starts only for a double tap; the one that is started over FEL (`u-boot-fel.bin`) is built with `THEA_ALWAYS_SCREEN`
- `new/`: the files the patches refer to, to be copied into the U-Boot tree
- `splash/`: the picture shown before the Amiga starts; `splash.py` packs it into a header when `build.sh` runs

`boot/build.sh` sets the configuration and builds it.
