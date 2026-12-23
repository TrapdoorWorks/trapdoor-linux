#!/bin/sh
L=/sys/class/leds/thea1200:green:hdd/brightness
echo 0 > $L
p=$(cat /sys/block/sda/stat 2>/dev/null)
while :; do
  s=$(cat /sys/block/sda/stat 2>/dev/null)
  if [ "$s" != "$p" ]; then echo 1 > $L; sleep 0.06; echo 0 > $L; p=$(cat /sys/block/sda/stat 2>/dev/null); fi
  sleep 0.05
done
