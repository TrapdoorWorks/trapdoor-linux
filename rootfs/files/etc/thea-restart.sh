# The last thing init does at shutdown. If an installer has been loaded (thea-installer), start it; otherwise restart.
# umount -a has been here: put back what kexec and the clock tool need
[ -e /proc/mounts ] || /usr/bin/busybox mount -t proc proc /proc 2>/dev/null
[ -d /sys/kernel ] || /usr/bin/busybox mount -t sysfs sys /sys 2>/dev/null
[ -e /dev/mem ] || /usr/bin/busybox mount -t devtmpfs dev /dev 2>/dev/null
if [ "$(cat /sys/kernel/kexec_loaded 2>/dev/null)" = 1 ]; then
  /usr/local/sbin/thea-cpuclk set 888 >/dev/null 2>&1     # nothing watches the temperature in the installer
  /usr/sbin/kexec -e
fi
/usr/bin/busybox reboot -f
