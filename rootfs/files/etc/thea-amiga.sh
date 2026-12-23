# What runs on the screen (tty1, respawned by init): the Amiga once after each start, then a shell.
# No automatic start:  touch /var/lib/thea/no-autostart
export HOME=/root
if [ ! -e /run/thea-amiga-ran ] && [ ! -e /var/lib/thea/no-autostart ] && command -v amiberry >/dev/null; then
  : > /run/thea-amiga-ran
  # the splash screen has the display until it ends
  n=0; while pgrep -f thea-splash-end >/dev/null && [ $n -lt 70 ]; do sleep 1; n=$((n+1)); done
  # with a saved default.uae the Amiga starts straight away; without one, Amiberry's menu opens to set it up
  if [ -f $HOME/Amiberry/Configurations/default.uae ]; then skip=-G; else skip=; fi
  amiberry $skip >/run/thea-amiga.log 2>&1
  # Amiberry switches the console keyboard off while it has the screen; if it was killed or crashed, it stays off
  perl -e 'ioctl(STDIN, 0x4B45, 3)'; stty sane     # KDSKBMODE, Unicode
  printf '\033[2J\033[H'
fi
exec /bin/bash -l
