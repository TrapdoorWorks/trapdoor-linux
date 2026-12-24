#!/bin/sh
# Load the temperature sensors and run the CPU clock governor. Started from inittab (respawn).
# The kernel has no cpufreq and the board no PMIC, so U-Boot's 888 MHz stays unless this raises it, and the governor
# (thea-cpuclk gov) is what keeps the higher clock safe: it steps down when hot and falls back if a sensor fails.
# Kernel command line:  thea.cpu=<MHz>  target clock (multiples of 24, 480..1800), default 1800
#                       thea.cpu=off    leave the clock at 888 MHz
B=/usr/bin/busybox
G=/usr/local/sbin/thea-cpuclk
log() { echo "thea-cpu: $*" > /dev/kmsg 2>/dev/null; }
idle() { while :; do $B sleep 3600; done; }
T=$($B sed -n 's/.*thea\.cpu=\([^ ]*\).*/\1/p' /proc/cmdline)
[ "$T" = off ] && { log "thea.cpu=off, the clock stays at the boot value"; idle; }
case "$T" in ''|*[!0-9]*) T=1800;; esac
[ -x $G ] || { log "$G missing, the clock stays at the boot value"; idle; }
$B modprobe nvmem_sunxi_sid 2>/dev/null
$B modprobe sun8i_thermal 2>/dev/null
# the governor reports each change: to a log (and the kernel's, see dmesg), not onto the user's screen
$G gov $T >> /run/thea-cpu.log 2>&1
# only reached if the governor refused its target or was stopped: wait before init respawns it
$B sleep 30
