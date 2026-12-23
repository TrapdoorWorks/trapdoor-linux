# Programs that run on the machine

- `thea-cpuclk.c`: clock governor (`rootfs/files/etc/thea-cpu.sh` starts it)
- `thea-button.c`: the rear button, short press shuts down, long press restarts
- `bigfont.c`: a 16x32 console font

`rootfs/build.sh` builds them into the system. By hand: `aarch64-linux-gnu-gcc -O2 -Wall -static -pthread -o name name.c`.
