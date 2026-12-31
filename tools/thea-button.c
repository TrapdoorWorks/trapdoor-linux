/* thea-button: the rear power button while Linux runs.  A short press shuts down (the boot loader then waits for the button),
 * holding it 2 seconds restarts; the floppy light comes on when you have held long enough.  Acts on release, so one press cannot
 * both shut the board down and start it again.   usage: thea-button [--test]   (--test only reports the presses) */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#define RPIO       0x07022000UL   /* R_PIO port L: PL3 = button (low while pressed), PL7 = floppy light */
#define CFG0       (0x00 / 4)
#define DAT        (0x10 / 4)
#define BUTTON     (1u << 3)
#define FLOPPY     (1u << 7)
#define TICK_MS    20
#define HOLD_MS    2000
#define DEBOUNCE   3              /* ticks the pin must agree before it counts */

int main(int argc, char **argv)
{
	int test = argc > 1 && !strcmp(argv[1], "--test");
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	volatile uint32_t *r = fd < 0 ? MAP_FAILED : mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, RPIO);
	if (r == MAP_FAILED) { perror("thea-button"); return 1; }
	r[CFG0] &= ~(0xfu << 12);                  /* PL3 as an input */

	int down = 0, agree = 0, held = 0, armed = 0;
	for (;; usleep(TICK_MS * 1000)) {
		int now = !(r[DAT] & BUTTON);
		if (now == down) agree = 0;
		else if (++agree >= DEBOUNCE) {
			down = now; agree = 0;
			if (down) held = 0;
			else if (armed) {
				int restart = held >= HOLD_MS;
				printf("%s press, %d ms: %s\n", restart ? "long" : "short", held, restart ? "restart" : "shut down");
				fflush(stdout);
				if (!test) {
					sync();
					if (restart) execl("/usr/local/sbin/reboot", "reboot", (char *)NULL);
					execl("/usr/local/sbin/shutdown", "shutdown", (char *)NULL);      /* the trapdoor app: to its menu */
					execl("/bin/busybox", "busybox", "poweroff", (char *)NULL);
					perror("thea-button");
					return 1;
				}
				if (restart) r[DAT] &= ~FLOPPY;
			}
		}
		if (!down) armed = 1;                  /* a button already held when we start does nothing */
		else if ((held += TICK_MS) == HOLD_MS && armed) r[DAT] |= FLOPPY;
	}
}
