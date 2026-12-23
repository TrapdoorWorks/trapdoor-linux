#!/bin/sh
# Runs on the ARM processor, in a chroot of the new tree with /proc and /dev mounted: Debian's second stage, then the setup.
# Needs the network: Amiberry's libraries come from Debian (copy /etc/resolv.conf in before the chroot).
# The ordinary user (THEA_USER, default guru) has sudo and no password: it cannot be used until "passwd <name>" sets one.
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LANG=C DEBIAN_FRONTEND=noninteractive DEBOOTSTRAP_DIR=/debootstrap
U=${THEA_USER:-guru}
/debootstrap/debootstrap --second-stage
# no services may start while we are in a chroot
printf '#!/bin/sh\nexit 101\n' > /usr/sbin/policy-rc.d; chmod 755 /usr/sbin/policy-rc.d
M=http://deb.debian.org/debian
printf 'deb %s trixie main\ndeb %s trixie-updates main\ndeb http://security.debian.org/debian-security trixie-security main\n' \
  $M $M > /etc/apt/sources.list
# Amiberry and the graphics libraries it draws with, without manuals and translations
# (/root/mesa holds Mesa built without LLVM, when the build was given one)
mesa=$(ls /root/mesa/*.deb 2>/dev/null || true)
apt-get -o APT::Sandbox::User=root update
apt-get -o APT::Sandbox::User=root -o Dpkg::Options::=--path-exclude=/usr/share/man/* -o Dpkg::Options::=--path-exclude=/usr/share/locale/* \
  -o Dpkg::Options::=--path-exclude=/usr/share/doc/* -o Dpkg::Options::=--path-include=/usr/share/doc/*/copyright \
  install -y --no-install-recommends /root/amiberry/*.deb $mesa libgl1 libegl1 libgles2 libgbm1 libgl1-mesa-dri libegl-mesa0
# held, or an upgrade would put Debian's Mesa and LLVM back; "apt-mark unhold" them to get Mesa updates that way
[ -z "$mesa" ] || apt-mark hold mesa-libgallium libgl1-mesa-dri libegl-mesa0 libglx-mesa0 libgbm1
rm -rf /root/amiberry /root/mesa /usr/sbin/policy-rc.d
id "$U" >/dev/null 2>&1 || useradd -m -s /bin/bash -G sudo,audio,video,input "$U"
mkdir -p /usr/local/share/consolefonts
gzip -dc /usr/share/consolefonts/Uni2-Terminus32x16.psf.gz > /usr/local/share/consolefonts/ter16x32.psf
rm -rf /var/cache/apt/archives/*.deb /var/lib/apt/lists/* /debootstrap
rm -f /etc/ssh/ssh_host_* /etc/dropbear/*_host_key /etc/resolv.conf     # host keys are made on each machine
[ "${THEA_TRIM:-1}" = 0 ] || /bin/sh /trim.sh
rm -f /finish.sh
echo "finish: done"
