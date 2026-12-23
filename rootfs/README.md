# Root file system

    rootfs/build.sh <work directory> <kernel/build.sh's out directory> <out.tar.gz>

Makes a Debian 13 tree: the packages in `packages.txt`, the services in `files/`, the programs from `tools/` and the kernel
modules. The startup ramdisk (`boot/ramdisk`) mounts it and changes nothing in it. Debian's second stage (`/finish.sh`)
runs on the machine; the installer will do that, and is not written yet.

SSH takes keys only: put `boot/authorized_keys` on a USB stick. The keys open root and the ordinary user (default `guru`),
which has sudo and no password until you set one.

Open: the screen and serial shells are root without a password. Amiberry starts on the screen after each start (`touch /var/lib/thea/no-autostart` to stop that); the side button opens
its menu. `trim.sh` takes out unused files at the end. From a shell, `amiga` starts it again. Put your Kickstart ROMs in `THEA1200/Kickstarts` on a USB stick. `/finish.sh` needs a network to install it.

`mesa.sh` rebuilds Debian's Mesa without LLVM, which the GPU does not need here; the build uses those packages and holds them, so
`apt upgrade` leaves them alone.
