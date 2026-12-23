# Startup ramdisk

    ./build.py <modules root> <static arm64 busybox> <thea_nand_blk.ko> <out initramfs.cpio.xz>

`kernel/build.sh` leaves the modules root in its `out/modroot`. It needs `depmod`.
