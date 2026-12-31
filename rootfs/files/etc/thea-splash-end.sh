# Ends the splash screen. Run by the startup ramdisk:  thea-splash-end.sh <picture shown: 1 or empty> <console log level>
P=/mnt/data/splash; [ -d $P ] || P=/usr/local/lib/trapdoor/splash      # the second: as a trapdoor app
if [ -n "$1" ]; then
  [ -x $P/warm ] && $P/warm load $P/list
  /usr/bin/busybox modprobe panfrost
  [ -x $P/handoff ] && /usr/bin/busybox timeout 60 $P/handoff $P/still.raw >/dev/null 2>&1 && exit 0
fi
sleep 10
/usr/bin/busybox chvt 1
echo "$2" > /proc/sys/kernel/printk
