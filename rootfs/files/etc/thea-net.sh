#!/bin/sh
# Wired network, then SSH (keys only). A USB stick with boot/authorized_keys on it sets who may log in as root: see README.md.
B=/mnt/usb/boot
log() { echo "thea-net: $*"; echo "thea-net: $*" > /dev/kmsg 2>/dev/null; }
start_ssh() {
  [ -x /usr/sbin/dropbear ] || return
  pgrep dropbear >/dev/null 2>&1 && { keep_root; return; }
  mkdir -p /root/.ssh /etc/dropbear; chmod 700 /root/.ssh
  [ -f $B/authorized_keys ] && cp $B/authorized_keys /root/.ssh/authorized_keys && chmod 600 /root/.ssh/authorized_keys
  # the same keys let the ordinary user (the first member of the sudo group) in
  u=$(sed -n 's/^sudo:[^:]*:[^:]*:\([^,]*\).*/\1/p' /etc/group)
  [ -f $B/authorized_keys ] && [ -n "$u" ] && [ -d /home/$u ] &&
    mkdir -p /home/$u/.ssh && cp $B/authorized_keys /home/$u/.ssh/authorized_keys && chown -R $u:$u /home/$u/.ssh && chmod 700 /home/$u/.ssh
  /usr/sbin/dropbear -R -s -p 22 && log "ssh server started (key login only)" && keep_root
}
# a plain-file root on trial has now shown it works
keep_root() {
  [ -f /mnt/data/roots/trying ] && cp /mnt/data/roots/selected /mnt/data/roots/proven && rm -f /mnt/data/roots/trying && sync && log "the new root is up, keeping it"
}
# 1) wired: a USB Ethernet adapter needs no configuration (DHCP on eth0)
for m in usbnet cdc_ether r8152 r8153_ecm ax88179_178a asix smsc95xx smsc75xx lan78xx; do busybox modprobe $m 2>/dev/null; done
n=0; while [ ! -d /sys/class/net/eth0 ] && [ $n -lt 8 ]; do busybox sleep 1; n=$((n+1)); done
# the adapter is sometimes not detected at power-on (replugging it fixes that): switch the empty USB ports off and on once
if [ ! -d /sys/class/net/eth0 ]; then
  log "no USB Ethernet adapter seen, resetting the empty USB ports"
  for p in /sys/bus/usb/devices/*-*:1.0/*-port*; do
    [ -e $p/device ] && continue
    [ -w $p/disable ] && { echo 1 > $p/disable; busybox sleep 1; echo 0 > $p/disable; }
  done
  n=0; while [ ! -d /sys/class/net/eth0 ] && [ $n -lt 8 ]; do busybox sleep 1; n=$((n+1)); done
fi
if [ -d /sys/class/net/eth0 ]; then
  busybox ifconfig eth0 up
  if busybox udhcpc -i eth0 -s /etc/thea-udhcpc.script -t 15 -T 2 -n; then start_ssh; exit 0; fi
  log "eth0 found but no DHCP lease"
fi
# 2) no wired lease yet (adapter plugged in late, cable connected late): keep checking in the background, forever
( while :; do
    if [ -d /sys/class/net/eth0 ] && ! busybox ifconfig eth0 | grep -q "inet addr"; then
      busybox ifconfig eth0 up
      busybox udhcpc -i eth0 -s /etc/thea-udhcpc.script -q -n -t 5 -T 2 && start_ssh
    fi
    busybox sleep 5
  done ) &
log "no Ethernet link yet, still watching"
