#!/bin/sh
# Wired network, then SSH (keys only, and never as root). Who may log in is never taken from a USB stick here: the installer adds keys, and
# so does "sudo thea-addkey" typed on the machine.
# this runs behind the user's screen: what it and its programs print goes to a log, not the console
exec >> /run/thea-net.log 2>&1
log() { echo "thea-net: $*"; echo "thea-net: $*" > /dev/kmsg 2>/dev/null; }
start_ssh() {
  [ -x /usr/sbin/dropbear ] || return
  pgrep dropbear >/dev/null 2>&1 && { keep_root; return; }
  mkdir -p /etc/dropbear
  /usr/sbin/dropbear -R -s -w -p 22 && log "ssh server started (keys only, not root)" && keep_root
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
