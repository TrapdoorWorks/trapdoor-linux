# Stop an Amiberry that has hung on the way to its menu, Stop or Quit, so that the screen comes back. Started from inittab.
# The hang (BlitterStudio/amiberry#2935, after the Amiga has used the network): the main thread waits for the thread
# "extended-trap" to end, and it never does. Normally that wait is over at once, so one that lasts is the hang. On arm64
# a thread waiting for another is in system call 98 (futex) with the other's number as the third value.
B=${THEA_BUSYBOX-/usr/bin/busybox}
P=${THEA_PROC:-/proc}
NOTE=${THEA_NOTE:-/run/thea-amiga-hung}
stuck() {   # <pid>: is its main thread waiting for extended-trap?
  read -r nr addr op val rest < $P/$1/task/$1/syscall 2>/dev/null || return 1
  [ "$nr" = 98 ] || return 1
  [ "$($B cat $P/$1/task/$((val))/comm 2>/dev/null)" = extended-trap ]
}
n=0; was=
while :; do
  p=$($B pidof amiberry); p=${p%% *}
  if [ -n "$p" ] && [ "$p" = "$was" ] && stuck $p; then n=$((n+1)); else n=0; fi
  was=$p
  if [ $n -ge ${THEA_PATIENCE:-4} ]; then
    # the note names the script that started it (bin/amiga), which says what happened
    $B awk '{ print $4 }' $P/$p/stat > $NOTE 2>/dev/null
    echo "thea-watch: Amiberry hung (amiberry#2935) and was stopped" > ${THEA_KMSG:-/dev/kmsg}
    kill $p 2>/dev/null; $B sleep 3; kill -9 $p 2>/dev/null
    n=0
    [ -z "$THEA_ONCE" ] || exit 0
  fi
  $B sleep ${THEA_EVERY:-3}
done
