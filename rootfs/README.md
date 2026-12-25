# Root file system

    rootfs/build.sh <work directory> <kernel/build.sh's out directory> <out.tar.gz>

Makes a Debian 13 tree: the packages in `packages.txt`, the services in `files/`, the programs from `tools/` and the kernel
modules. The startup ramdisk (`boot/ramdisk`) mounts it and changes nothing in it. Debian's second stage (`/finish.sh`)
is run in a chroot on an ARM processor; the GitHub build does that, so the installed system is complete.

The screen and Amiberry run as the ordinary user (default `guru`); the first start asks for its password, which `sudo` needs. SSH takes keys only and refuses root. The installer adds `trapdoor/authorized_keys` from its stick when it installs or updates; on a running machine, `sudo thea-addkey` reads `authorized_keys` from a stick, shows it and asks. A stick alone never adds a key. The keys open `guru` only: `ssh guru@<address>`.

The serial console (it needs the case open) is still a root shell without a password. The screen starts at a welcome screen and a shell; Amiberry starts by itself only after `thea-autostart on [configuration]`
(`off` as shipped). `thea-updatecheck` (on as shipped) says when GitHub has a newer release, and only says so. The side button
opens Amiberry's menu. `sudo thea-backup`, `thea-restore` and `thea-update` close Linux and `kexec` into the installer that comes
with the system, so none of them needs a PC. `trim.sh` takes out unused files at the end. From a shell, `amiga` starts it, `amiga --list` shows your saved configurations and `amiga <name>` starts one of them. Its messages go to `~/.cache/trapdoor/amiga.log`. Put your Kickstart ROMs in `THEA1200/Kickstarts` on a USB stick.

`mesa.sh` rebuilds Debian's Mesa without LLVM, which the GPU does not need here; the build uses those packages and holds them, so
`apt upgrade` leaves them alone.
