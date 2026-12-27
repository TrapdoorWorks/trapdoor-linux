/* Front lights and the power button while the boot loader works. Included by thea_nand.c in U-Boot only.
 *
 *   loading the boot area : floppy light flickers unevenly, like a disk drive at work
 *   loaded, not pressed   : floppy light solid
 *   button pressed        : floppy light off, green power light on (a press during loading is remembered: green comes on at once)
 *   loading failed        : floppy light gives three short flashes, pause, and again
 *
 * A reboot does not wait: Linux leaves a note in an RTC general purpose register, which survives a reset, just before it
 * restarts (/usr/local/sbin/reboot). It is read and erased at every start, so a shutdown or a power-on finds none and waits.
 *
 * A shutdown leaves a note of its own: with either note the green light stays on (the monitor stub lights it again, uboot/pkg-monitor-stub.S)
 * (after a shutdown until the floppy light goes solid, after a reboot for good). After a power-on there is no note and it stays off.
 *
 * R_PIO port L: PL3 = power button (low while pressed), PL4 = power, PL6 = HDD, PL7 = floppy.
 */
#ifndef THEA_LEDS_HOST_TEST
#include <time.h>
#endif

#define RPIO_CFG0 0x07022000UL
#define RPIO_DAT  0x07022010UL
#define PL_BUTTON (1u << 3)
#define PL_POWER  (1u << 4)
#define PL_HDD    (1u << 6)
#define PL_FLOPPY (1u << 7)
#define THEA_NOTE  0x0700011CUL
#define NOTE_REBOOT 0x54484541u
#define NOTE_OFF    0x54484F46u	/* left by a shutdown */
#define NOTE_AMIGA  0x5448454Du	/* a restart asked for by BareMetal1200: as a reboot, and into it again */
/* tells BareMetal1200 that this loader knows NOTE_AMIGA */
#define THEA_CAN    0x07000118UL
#define CAN_AMIGA   0x54484D31u
#define FAIL_STEP_MS 150

/* The pretend disk drive: milliseconds lit, dark, lit, dark, ... and then over again. Runs of short flickers (reading),
 * longer gaps (the head moving). It is never lit for long, so it cannot be taken for the steady "press the button". */
static const unsigned short disk_ms[] = {
	 90,  30,  40,  20, 160,  40,  30,  25,  70, 220,  25,  60,  25,  35, 210,  30,
	 50,  20,  50, 130, 120,  25,  35,  90,  20,  20,  20,  20, 260,  50,  60, 310,
	 45,  35, 180,  20,  30,  70, 100,  30,  25,  25,  80, 170,
};

static int led_loading, led_pressed, led_low_reads, led_reboot, led_amiga;
static ulong led_start;

static void led_set(u32 bit, int on)
{
	u32 v = readl(RPIO_DAT);

	writel(on ? v | bit : v & ~bit, RPIO_DAT);
}

static void led_init(int power)
{
	/* PL3 input (function 0), PL4, PL6, PL7 outputs (function 1) */
	u32 v = readl(RPIO_CFG0);

	v &= ~((0xfu << 12) | (0xfu << 16) | (0xfu << 24) | (0xfu << 28));
	v |= (1u << 16) | (1u << 24) | (1u << 28);
	writel(v, RPIO_CFG0);
	led_set(PL_POWER, power);
	led_set(PL_HDD, 0);
	led_set(PL_FLOPPY, 0);
}

static void stick_tap(void);

/* two low reads in a row count as a press */
static void led_button(void)
{
	led_low_reads = (readl(RPIO_DAT) & PL_BUTTON) ? 0 : led_low_reads + 1;
	stick_tap();
	if (led_low_reads >= 2 && !led_pressed) {
		led_pressed = 1;
		led_set(PL_POWER, 1);
	}
}

static int disk_lit(ulong ms)
{
	ulong total = 0;
	unsigned int i;

	for (i = 0; i < sizeof(disk_ms) / sizeof(disk_ms[0]); i++)
		total += disk_ms[i];
	ms %= total;
	for (i = 0; ms >= disk_ms[i]; i++)
		ms -= disk_ms[i];
	return !(i & 1);
}

static void led_load_begin(void)
{
	u32 note = readl(THEA_NOTE);

	led_amiga = note == NOTE_AMIGA;
	led_init(note == NOTE_OFF || note == NOTE_REBOOT || led_amiga);
	led_reboot = note == NOTE_REBOOT || led_amiga;
	writel(0, THEA_NOTE);
	writel(CAN_AMIGA, THEA_CAN);
	led_pressed = 0;
	led_low_reads = 0;
	led_loading = 1;
	led_start = get_timer(0);
	led_set(PL_FLOPPY, 1);
}

/* called for every page read: cheap, two register reads */
static void led_tick(void)
{
	if (!led_loading)
		return;
	led_button();
	led_set(PL_FLOPPY, disk_lit(get_timer(led_start)));
}

#include "thea_stick.h"

static int led_wait(void)
{
	led_loading = 0;
	stick_first();
	if (!led_pressed && !led_reboot && !stick_waited) {
		led_set(PL_FLOPPY, 1);
		led_set(PL_POWER, 0);
		printf("THEA: loaded, waiting for the power button\n");
		while (!led_pressed) {
			if (ctrlc())
				return -1;
			led_button();
			stick_watch();
			mdelay(10);
		}
	}
	led_set(PL_FLOPPY, 0);
	if (!stick_waited)
		stick_count();
	stick_waited = 1;
	if (led_amiga)			/* nobody tapped: say two taps for them */
		env_set_ulong("thea_taps", 2);
	led_set(PL_POWER, 1);
	printf("THEA: %s\n", led_pressed ? "button pressed" : "restarting after a reboot, not waiting");
	return 0;
}

static void led_fail(void)
{
	led_loading = 0;
	led_init(0);
	printf("THEA: loading failed (Ctrl-C for the prompt)\n");
	for (int i = 0; !ctrlc(); i = (i + 1) % 12) {
		led_set(PL_FLOPPY, i < 6 && !(i & 1));
		mdelay(FAIL_STEP_MS);
	}
}
