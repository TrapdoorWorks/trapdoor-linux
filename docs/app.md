# trapdoor-linux as a trapdoor app

Written 2026-12-30, from this repository, [trapdoor](https://github.com/TrapdoorWorks/trapdoor) and its `docs/apps.md`.

**Where it stands (2026-12-30).** On the machine: trapdoor starts our kernel with its device tree, and the picture and
keyboard work (step 1). Built, and tried only in QEMU: the whole system from the stick and a clean shutdown (steps 2
and 3), on FAT32 and exFAT. Updates and the release zip are not built.

The app's parts are in `app/`: `init` (its ramdisk), `leave` (the end of a shutdown), `files/` (what replaces the NAND
system's files) and `build.sh`, which makes the folder from a finished root tree. The rest is shared with the NAND build;
a shared script knows it runs as an app by `/run/app`.

## Aim

Linux starts from trapdoor's menu and lives entirely on the USB stick. The NAND stays stock's plus trapdoor's loader.
Installing Linux is copying a folder; removing it is deleting the folder.

The NAND install stays as the fallback until the app has run well on a machine.

## On the stick

A FAT32 or exFAT stick, as trapdoor already uses. No partitioning.

```
trapdoor/apps/linux/
  app.txt         name, kernel, initrd, dtb
  Image           the kernel
  initrd          the startup ramdisk
  thea1200.dtb    the device tree (boot/make_dts.py)
  root.squashfs   the Debian system, read-only
  system.img      ext4: changes to the system (apt, configuration, passwords, keys)
  home.img        ext4: the home folders
```

```
name=Linux
kernel=Image
initrd=initrd
dtb=thea1200.dtb
```

No `args`: the kernel has its command line compiled in (`CMDLINE_FORCE`).

FAT cannot hold Linux permissions or links, so the two writable parts are ext4 filesystems in files. Their sizes are
fixed, and on FAT32 each file is at most 4 GB. They ship empty and zipped.

The stick stays in while Linux runs.

## The owner's Amiga files

Agreed 2026-12-30: one set for stock, Linux and bare metal, built round the names stock has, which cannot be changed.

```
thea1200_system.vhd, thea1200_work.vhd   stock's drives (or .hdf)
THEA1200/Kickstarts, THEA1200/whdboot    stock's and Retro Games' WHDLoad package: read, never written
Amiga/roms, harddrives, floppies, shared Linux and bare metal; stock can load floppies from there too
```

Stock's names are from the text in its launcher (1.0.5); where it wants the two drives is not tried. It reads FAT only. On the machine
(2026-12-30) stock works with this layout on the stick and loads an `.adf` from `Amiga/floppies`.

The ramdisk makes the `Amiga` folders if they are missing. Amiberry's floppy and hard drive folders are the ones there. It takes
only one folder of Kickstarts, so `thea-kickstarts.sh` makes `/run/kickstarts`, links to those in both places.

## Starting

trapdoor's `thea_app` loads the kernel at 0x44000000, the ramdisk at 0x48000000 and the device tree at 0x4fa00000, sets
`/chosen/trapdoor,app-folder` and runs `booti`. The kernel must stay below 64 MB in memory (a build of 2026-12-19 is
about 39 MB).

The ramdisk then:

1. loads the stick's USB drivers, and `exfat`, `squashfs` and `overlay`, all from itself. The picture comes after the stick
   and the USB 3 controller last: started earlier, its hub (with the keyboard) did not come up;
2. reads `/proc/device-tree/chosen/trapdoor,app-folder` and waits for the disk that has that folder;
3. mounts the stick, **with the ordinary user as owner** of its files (FAT and exFAT take that only at mount);
4. mounts `root.squashfs`, puts `system.img` over it with overlayfs, and mounts `home.img` on `/home`;
5. moves the stick to `/mnt/usb`, all of it, and switches to the new root.

If any of this fails it says which file, on the screen, lets go of the stick and gives a shell. The kernel's messages up to the
hand-over are kept in `boot.log` in the app's folder.

The images are attached with `losetup` and then mounted. BusyBox's `mount -o loop` keeps the loop device open for writing
meanwhile, and this kernel then refuses the mount.

The files on the stick belong to user 1000, the first ordinary user, so that user could also change the system's own images.

`rc.thea` must no longer unmount and remount `/mnt/usb`: that cannot work while the system is mounted from the stick.

## Shutting down

The stick must be left clean. trapdoor does not write to a stick marked dirty, so no settings and no backups.
`umount -a -r` is not enough: the root itself is held by files on the stick.

So `shutdown` and the power button tell init to stop everything and then run `leave` in its own place, from
`/run/exit`, which is in memory. It:

1. makes `/run/exit` the root and unmounts the old one, `/home` and the images;
2. detaches the loop devices;
3. unmounts the stick;
4. restarts.

It always ends in trapdoor's menu; the machine is switched off from there. `reboot` does the same, and there is no `poweroff`.
`busybox reboot` and `busybox poweroff` go round this and leave the stick marked.

`shutdown` leaves the restart note in the RTC register 0x0700011C (see below), which brings up trapdoor's menu at once. `reboot baremetal`
is removed.

A pulled plug can still leave the stick dirty. The guide says to shut down first.

## Updating

A new `root.squashfs` must not meet an old `system.img`: changed files there, the package database among them, would
hide the new system's.

An update therefore brings the new kernel, ramdisk, device tree, `root.squashfs` and an empty `system.img.new`. At the
next start the ramdisk:

1. copies the kept files (passwords, users, SSH keys, host name, `thea-*` settings) from the old system into the new
   image, using the installer's keep list;
2. keeps the old image as `system.img.old`;
3. puts the new one in its place.

`home.img` is not touched. Programs added with `apt` are lost, as with today's update.

Each release has to record which `root.squashfs` a `system.img` belongs to, so that a half-copied update is refused.

## Changes needed in trapdoor

- **`dtb=` in `app.txt`** (`app/apps.c`, `app/launch.c`, `thea_app` in `boot/uEnv.txt`, which the build copies into the
  stick's `boot.txt`). Without it the kernel gets U-Boot's device tree. No NAND write.
- **Read the apps' notes in 0x0700011C.** BareMetal1200 and trapdoor-linux leave notes there, where trapdoor marks
  "power has stayed on". trapdoor is being changed to know them, so Linux can keep writing the shutdown note
  (0x54484F46) and the restart note (0x54484541, which brings up trapdoor's menu).

## Changes needed here

| Part | Change |
|---|---|
| `boot/ramdisk/` | new `init` and shutdown script; drop NAND, UBI and the trial-root logic |
| `rootfs/` | build a squashfs and the two images; `rc.thea`, restart and shutdown scripts, `thea-usb.sh` (never let go of the system's stick) |
| `rootfs/` | remove `thea-keep.sh` and the trial mark in `thea-net.sh`; splash files move out of `/mnt/data` |
| `rootfs/` | remove `thea-backup`, `thea-restore`, `thea-update` and `thea-installer` |
| `kernel/` | the NAND driver is not built for the app |
| `.github/workflows/` | make an app zip: the folder above |

Not used by the app, and kept for the NAND install: U-Boot, `boot/tf-a`, `boot/pack.py`, `installer/`.

trapdoor's BL31 already contains this repository's patch.

## Order of work

1. trapdoor: `dtb=`. Start today's kernel and device tree with a ramdisk that only opens a shell. Check HDMI, USB,
   keyboard and restart, and the clock settings `thea_app` makes, which the old boot chain did not.
2. Mount `root.squashfs` and the images from the stick. Built; to be tried on the machine.
3. Clean shutdown; check the stick on a PC afterwards. Built; to be tried on the machine.
4. Updates.
5. The release zip and the owner's guide.

## Open

- Image sizes (now 512 MB for the system, 1 GB for home), and whether `home.img` can be grown on the machine.
- Speed from a stick, `apt` above all.
- Moving files over from a NAND install: copy them off before going back to stock.
- What happens with more than one stick: trapdoor handles one disk today.
