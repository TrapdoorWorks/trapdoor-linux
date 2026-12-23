# A root on trial (roots/trying, set by the startup script) is kept once it has a network address and SSH is running.
n=0
while [ -f /mnt/data/roots/trying ] && [ $n -lt 60 ]; do
  if pgrep dropbear >/dev/null && ip -4 addr show eth0 2>/dev/null | grep -q inet; then
    cp /mnt/data/roots/selected /mnt/data/roots/proven && rm -f /mnt/data/roots/trying; sync; echo "thea-keep: the new root is up, keeping it" > /dev/kmsg
  fi
  n=$((n+1)); sleep 2
done
