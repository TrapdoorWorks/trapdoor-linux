#!/bin/sh
# A FAT or exFAT stick plugged in after power-on is mounted at /mnt/usb, and let go of when it is pulled out. (A stick
# present at power-on is already mounted by the startup ramdisk.) This looks every two seconds: the kernel has no
# inotify, so udev does not report new drives. Started from inittab (respawn).
M=${THEA_MNT:-/mnt/usb}; DEV=${THEA_DEV:-/dev}; MOUNTS=${THEA_MOUNTS:-/proc/mounts}

disks() { for d in "$DEV"/sd[a-z] "$DEV"/sd[a-z][0-9]; do [ -e "$d" ] && echo "$d"; done; }
mounted() { awk -v m="$M" '$2 == m { print $1; exit }' "$MOUNTS"; }

# as the ordinary user (the member of sudo), so that the Amiga can read and save on it
u=$(sed -n 's/^sudo:[^:]*:[^:]*:\([^,]*\).*/\1/p' /etc/group)
o=rw; i=$(id -u "$u" 2>/dev/null) && [ -n "$u" ] && o=rw,uid=$i,gid=$i

try() {   # <device>
  mount -t vfat -o "$o,iocharset=ascii,flush" "$1" "$M" 2>/dev/null || mount -t exfat -o "$o" "$1" "$M" 2>/dev/null
}

# one look: a drive that has just appeared is tried once, so one that was unmounted by hand stays unmounted
look() {
  src=$(mounted)
  if [ -n "$src" ] && [ ! -e "$src" ]; then umount -l "$M" && echo "thea-usb: $src was pulled out"; fi
  now=$(disks)
  for d in $now; do
    case " $seen " in *" $d "*) continue ;; esac
    [ -n "$(mounted)" ] || { try "$d" && echo "thea-usb: $d is at $M"; }
  done
  seen=$(echo $now)
}

[ -n "$THEA_TEST" ] && return 0
seen=$(echo $(disks))
while :; do
  look >> /run/thea-usb.log 2>&1
  sleep 2
done
