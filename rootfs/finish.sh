#!/bin/sh
# Runs on the ARM processor, in a chroot of the new tree with /proc and /dev mounted: Debian's second stage, then the setup.
# The ordinary user (THEA_USER, default guru) has sudo and no password: it cannot be used until "passwd <name>" sets one.
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LANG=C DEBIAN_FRONTEND=noninteractive DEBOOTSTRAP_DIR=/debootstrap
U=${THEA_USER:-guru}
/debootstrap/debootstrap --second-stage
M=http://deb.debian.org/debian
printf 'deb %s trixie main\ndeb %s trixie-updates main\ndeb http://security.debian.org/debian-security trixie-security main\n' \
  $M $M > /etc/apt/sources.list
id "$U" >/dev/null 2>&1 || useradd -m -s /bin/bash -G sudo,audio,video,input "$U"
mkdir -p /usr/local/share/consolefonts
gzip -dc /usr/share/consolefonts/Uni2-Terminus32x16.psf.gz > /usr/local/share/consolefonts/ter16x32.psf
rm -rf /var/cache/apt/archives/*.deb /var/lib/apt/lists/* /debootstrap
rm -f /etc/ssh/ssh_host_* /etc/dropbear/*_host_key /etc/resolv.conf     # host keys are made on each machine
rm -f /finish.sh
echo "finish: done"
