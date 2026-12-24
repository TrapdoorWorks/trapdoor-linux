# What runs on the screen (tty1, respawned by init). It starts as root, to get the machine ready; the Amiga (once after
# each start) and the shell after it run as the ordinary user, who has sudo. The first start asks for that user's password.
# No automatic start:  touch /var/lib/thea/no-autostart
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
U=$(sed -n 's/^sudo:[^:]*:[^:]*:\([^,]*\).*/\1/p' /etc/group)
H=/home/$U
# the splash screen has the display until it ends, and clears the console as it goes
n=0; while pgrep -f thea-splash-end >/dev/null && [ $n -lt 70 ]; do sleep 1; n=$((n+1)); done
if [ -z "$U" ] || [ ! -d "$H" ]; then
  echo "There is no ordinary user on this system: this shell is root."
  export HOME=/root; exec /bin/bash -l
fi
# full paths for setpriv and passwd: this runs in BusyBox's shell, which would use its own programs of those names, and
# its setpriv cannot change the user
as_user() {
  /usr/bin/setpriv --reuid "$U" --regid "$U" --init-groups env -i HOME="$H" USER="$U" LOGNAME="$U" SHELL=/bin/bash TERM="${TERM:-linux}" \
    PATH=/usr/local/bin:/usr/local/sbin:/usr/bin:/usr/sbin:/bin:/sbin "$@"
}
# if that cannot be done, say so and leave a shell: init would otherwise start this again and again
if ! as_user true; then
  echo "Could not switch to the user $U: this shell is root. Please report this."
  export HOME=/root; exec /bin/bash -l
fi
# from here the screen is the user's: only kernel errors are printed on it. dmesg still shows everything.
echo 4 > /proc/sys/kernel/printk

# BEGIN move_amiga: an update from a system where the Amiga ran as root: its files move to the user, once
move_amiga() {   # <root's home> <user's home>
  [ -d "$1/Amiberry" ] && [ ! -e "$2/Amiberry" ] || return 0
  mv "$1/Amiberry" "$2/Amiberry" || return 1
  [ ! -f "$1/.config/amiberry/amiberry.conf" ] ||
    { mkdir -p "$2/.config/amiberry" && cp "$1/.config/amiberry/amiberry.conf" "$2/.config/amiberry/amiberry.conf"; }
  for f in "$2/.config/amiberry/amiberry.conf" "$2"/Amiberry/Configurations/*.uae; do
    [ -f "$f" ] && sed -i "s|$1/|$2/|g" "$f"
  done
  sync
}
# END move_amiga
move_amiga /root "$H"
find "$H" ! -user "$U" -exec chown -h "$U:$U" {} +           # nothing is written when all is already right
sh /etc/thea-devperms.sh once
chown "$U" /dev/tty1

# a password, or sudo cannot be used (and nothing else on the screen or the network is root)
while :; do
  case "$(awk -F: -v u="$U" '$1 == u { print $2 }' /etc/shadow)" in ''|'!'*|'*'*) ;; *) break ;; esac
  printf '\033[2J\033[H\nWelcome to Trapdoor Linux.\n\nYour account is "%s". Choose a password for it now.\n' "$U"
  printf 'You will need it for sudo, to administer the machine. The Amiga starts without it.\n'
  a=$(ip -4 -o addr show eth0 2>/dev/null | awk '{ sub("/.*", "", $4); print $4 }')
  [ -z "$a" ] || printf 'Over the network (with an SSH key):  ssh %s@%s\n' "$U" "$a"
  printf '\n'
  /usr/bin/passwd "$U" && sync && break
  sleep 3
done

cd "$H" || exit 1
# the console font now, before anything is drawn: changing it later would reshape what is on the screen
/usr/local/bin/bigfont /usr/local/share/consolefonts/ter16x32.psf /dev/tty1 2>/dev/null

# is there a newer release? One quick try if the network is up, else it keeps trying behind the screen
if [ -n "$(ip -4 -o addr show eth0 2>/dev/null)" ]; then
  as_user /usr/local/bin/thea-updatecheck --fetch once </dev/null >/dev/null 2>&1
else
  as_user /usr/local/bin/thea-updatecheck --fetch </dev/null >/dev/null 2>&1 &
fi

choice=$(as_user cat "$H/.config/trapdoor/autostart" 2>/dev/null)
if [ -n "$choice" ] && [ ! -e /run/thea-amiga-ran ] && command -v amiberry >/dev/null; then
  : > /run/thea-amiga-ran
  cfg=$H/Amiberry/Configurations/$choice.uae
  # -G: straight into the Amiga. Without a saved default.uae, Amiberry's menu opens to set one up
  if [ "$choice" = default ]; then
    if [ -f "$cfg" ]; then set -- -G; else set --; fi
  else
    set -- -f "$cfg" -G
  fi
  if [ "$choice" = default ] || [ -f "$cfg" ]; then
    as_user /usr/local/bin/amiga "$@" >/run/thea-amiga.log 2>&1
    printf '\033[2J\033[H'
  else
    printf 'The configuration "%s" is not there, so the Amiga was not started. See: thea-autostart\n' "$choice"
  fi
fi
as_user /usr/local/bin/thea-welcome
as_user /bin/bash -l
