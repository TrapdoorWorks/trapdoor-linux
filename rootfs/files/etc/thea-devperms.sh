# Let the ordinary user reach the screen, sound and controllers. Nothing runs udev here, so the device files stay root's
# own until this hands them to their groups; it keeps looking, for things plugged in later. /dev is in memory only.
# usage: thea-devperms.sh [once]
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
give() {   # <group> <folder or file...>
  g=$1; shift
  find "$@" -type c ! -group "$g" -exec chgrp "$g" {} \; -exec chmod 660 {} \; 2>/dev/null
}
while :; do
  give video /dev/dri /dev/fb0
  give input /dev/input
  give audio /dev/snd
  [ "$1" = once ] && exit 0
  sleep 2
done
