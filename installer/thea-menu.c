// SPDX-License-Identifier: MIT
/*
 * thea-menu: a menu on the TV for the installer, driven by a keyboard, a mouse or a gamepad.
 *
 *   thea-menu [--hold <item>] [--out <tty>] [--scene <picture>] [--fb <device>] [--dev <event file>] <title> <item> [<item>...]
 *
 * The exit status is the number of the item chosen, counting from 1; 100 if the menu could not run.
 * Up and down: arrow keys, the stick or d-pad, or moving the mouse. Choose: Enter, any pad button, or a mouse click.
 * --hold <item>   that item is taken only when the button has been held down for three seconds: for anything that erases.
 * --out <tty>     where to draw (default: standard output)
 * --scene <file>  draw on the monitor in this picture, through the framebuffer (--fb, default /dev/fb0)
 * --dev <file>    read events from this file only (for tests on a PC)
 *
 * The first item is highlighted at the start, so put the harmless one there.
 *
 * Build: gcc -O2 -Wall -static -o thea-menu installer/thea-menu.c
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <stdint.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define DEVICES  32
#define HOLD_MS  3000
#define MOUSE    40                              /* mouse movement that counts as one step */
#define FAILED   100

struct dev { int fd, number, lo, hi, zone, hat; };
static struct dev dev[DEVICES];
static int devs;
static FILE *out;

static long long ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* open whatever input devices there are; called again while waiting, so that one plugged in later works too */
static void find_devices(const char *only)
{
	for (int n = 0; n < (only ? 1 : DEVICES); n++) {
		int known = 0;
		for (int i = 0; i < devs; i++) known |= dev[i].number == n;
		if (known || devs == DEVICES) continue;
		char path[64];
		snprintf(path, sizeof path, "/dev/input/event%d", n);
		int fd = open(only ? only : path, O_RDONLY | O_NONBLOCK);
		if (fd < 0) continue;
		struct dev *d = &dev[devs++];
		*d = (struct dev){ .fd = fd, .number = n, .lo = 0, .hi = 255 };
		struct input_absinfo a;
		if (!ioctl(fd, EVIOCGABS(ABS_Y), &a) && a.maximum > a.minimum) { d->lo = a.minimum; d->hi = a.maximum; }
		ioctl(fd, EVIOCGRAB, 1);                 /* keys must not pile up for the shell that follows */
	}
}

/* ---------------------------------------------------------------- the picture
 *
 * The menu on the screen of the monitor in the scene (a raw 1920x1080 picture, blue green red unused). Drawn into memory
 * and copied to the framebuffer, scaled if the screen is another size. Without a scene or a framebuffer: text. */
#define SW 1920
#define SH 1080
#define LEFT 655                                 /* the monitor's screen in the scene */
#define TOP 107
#define WIDE 612
#define HIGH 398

static const unsigned char FONT[59][7] = {   /* " " to "Z", five bits a row */
	{0,0,0,0,0,0,0},{4,4,4,4,4,0,4},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{4,4,8,0,0,0,0},
	{2,4,8,8,8,4,2},{8,4,2,2,2,4,8},{0,0,0,0,0,0,0},{0,4,4,31,4,4,0},{0,0,0,0,12,4,8},{0,0,0,14,0,0,0},{0,0,0,0,0,12,12},{0,1,2,4,8,16,0},
	{14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,30,1,1,17,14},{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},
	{14,17,17,14,17,17,14},{14,17,17,15,1,1,14},{0,12,12,0,12,12,0},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{14,17,1,2,4,0,4},
	{0,0,0,0,0,0,0},{14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{14,17,16,23,17,17,15},
	{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},{7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},{17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
	{30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,27,17},
	{17,17,10,4,10,17,17},{17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
};

static uint32_t *scene, *canvas, *fb;
static unsigned fbw, fbh, stride;                /* stride in pixels */

static void picture(const char *file, const char *device)
{
	FILE *f = fopen(file, "rb");
	if (!f) return;
	scene = malloc(SW * SH * 4);
	canvas = malloc(SW * SH * 4);
	if (!scene || !canvas || fread(scene, 4, SW * SH, f) != SW * SH) { fclose(f); return; }
	fclose(f);
	int fd = open(device, O_RDWR);
	if (fd < 0) return;
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo x;
	size_t len = SW * SH * 4;
	fbw = stride = SW;
	fbh = SH;
	if (!ioctl(fd, FBIOGET_VSCREENINFO, &v) && !ioctl(fd, FBIOGET_FSCREENINFO, &x)) {
		if (v.bits_per_pixel != 32) return;
		fbw = v.xres; fbh = v.yres; stride = x.line_length / 4; len = (size_t)x.line_length * v.yres;
	} else if (ftruncate(fd, len)) return;                  /* a plain file, for a preview on a PC */
	void *m = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m != MAP_FAILED) fb = m;
}

static void box(int x, int y, int w, int h, uint32_t colour)
{
	for (int j = y; j < y + h; j++)
		for (int i = x; i < x + w; i++)
			if (i >= LEFT && i < LEFT + WIDE && j >= TOP && j < TOP + HIGH) canvas[j * SW + i] = colour;
}

/* one line of up to n letters, its middle in the middle of the screen; "bands" colours it like the splash */
static void line(const char *s, int n, int y, int size, uint32_t colour, int bands)
{
	static const uint32_t STOPS[] = { 0xffee77, 0xffcc44, 0xffaa22, 0xff8822, 0xff6622, 0xee4433, 0xcc2255, 0xaa2277,
					   0x882299, 0x6633aa, 0x4444bb, 0x2266cc, 0x1188cc };
	int x = LEFT + (WIDE - (n * 6 - 1) * size) / 2;
	for (int k = 0; k < n; k++, x += 6 * size) {
		int c = toupper((unsigned char)s[k]);
		if (c < 32 || c > 'Z') c = '?';
		for (int r = 0; r < 7; r++)
			for (int b = 0; b < 5; b++)
				if (FONT[c - 32][r] >> (4 - b) & 1)
					box(x + b * size, y + r * size, size, size, bands ? STOPS[r * 2] : colour);
	}
}

/* text broken between words into lines of at most "most" letters; returns where the next line would go */
static int words(const char *s, int most, int y, int size, uint32_t colour)
{
	while (*s) {
		int n = strlen(s);
		if (n > most) {
			for (n = most; n && s[n] != ' '; n--) ;
			if (!n) n = most;
		}
		line(s, n, y, size, colour, 0);
		y += 10 * size;
		s += n;
		while (*s == ' ') s++;
	}
	return y;
}

static void paint(const char *title, char **item, int count, int at, int hold, int percent)
{
	memcpy(canvas, scene, SW * SH * 4);
	line("TRAPDOOR", 8, TOP + 22, 6, 0, 1);
	int y = words(title, 32, TOP + 90, 3, 0xaaa4b6) + 14;
	for (int i = 0; i < count; i++, y += 38) {
		if (i == at) box(LEFT + 24, y - 8, WIDE - 48, 37, i == hold ? 0xee4433 : 0xffaa22);
		int n = strlen(item[i]);
		line(item[i], n > 30 ? 30 : n, y, 3, i == at ? 0x0f0d14 : 0xf0eee6, 0);
	}
	if (percent >= 0) {
		box(LEFT + 60, TOP + HIGH - 48, WIDE - 120, 18, 0x39343f);
		box(LEFT + 60, TOP + HIGH - 48, (WIDE - 120) * percent / 100, 18, 0xee4433);
		line("keep holding", 12, TOP + HIGH - 24, 2, 0xf0eee6, 0);
	} else {
		const char *help = !devs ? "plug in a mouse, pad or keyboard" : at == hold ? "hold the button to choose" : "up and down, then press";
		line(help, strlen(help), TOP + HIGH - 30, 2, 0x8c8698, 0);
	}
	for (unsigned j = 0; j < fbh; j++) {
		const uint32_t *from = canvas + (size_t)(j * SH / fbh) * SW;
		if (fbw == SW) memcpy(fb + (size_t)j * stride, from, SW * 4);
		else for (unsigned i = 0; i < fbw; i++) fb[(size_t)j * stride + i] = from[i * SW / fbw];
	}
}

static void draw(const char *title, char **item, int count, int at, int hold, int percent)
{
	if (fb) { paint(title, item, count, at, hold, percent); return; }
	fprintf(out, "\033[2J\033[H\n  %s\n\n", title);
	for (int i = 0; i < count; i++)
		fprintf(out, "  %s %s%s\033[0m\n", i == at ? "\033[7m>" : " ", item[i], i == hold ? "  (hold to choose)" : "");
	if (percent >= 0) {
		fprintf(out, "\n  keep holding  [");
		for (int i = 0; i < 20; i++) fputc(i < percent / 5 ? '#' : '.', out);
		fprintf(out, "]\n");
	} else
		fprintf(out, "\n  up and down to move, a button or Enter to choose\n");
	if (!devs) fprintf(out, "\n  plug in the mouse, the gamepad or a keyboard\n");
	fflush(out);
}

/* what one event asks for */
enum { NOTHING, UP, DOWN, PRESS, RELEASE };

static int meaning(struct dev *d, const struct input_event *e)
{
	static int moved;
	if (e->type == EV_KEY) {
		if (e->value == 2) return NOTHING;       /* a key repeating */
		if (e->code == KEY_UP) return e->value ? UP : NOTHING;
		if (e->code == KEY_DOWN) return e->value ? DOWN : NOTHING;
		if (e->code == KEY_ENTER || e->code == KEY_KPENTER || e->code == KEY_SPACE || (e->code >= BTN_MISC && e->code < KEY_OK))
			return e->value ? PRESS : RELEASE;
	} else if (e->type == EV_REL && e->code == REL_Y) {
		moved += e->value;
		if (moved >= MOUSE) { moved = 0; return DOWN; }
		if (moved <= -MOUSE) { moved = 0; return UP; }
	} else if (e->type == EV_ABS && e->code == ABS_HAT0Y) {
		int was = d->hat;
		d->hat = e->value < 0 ? -1 : e->value > 0;
		if (d->hat != was && d->hat) return d->hat < 0 ? UP : DOWN;
	} else if (e->type == EV_ABS && e->code == ABS_Y) {
		int quarter = (d->hi - d->lo) / 4, was = d->zone;
		d->zone = e->value < d->lo + quarter ? -1 : e->value > d->hi - quarter;
		if (d->zone != was && d->zone) return d->zone < 0 ? UP : DOWN;
	}
	return NOTHING;
}

int main(int argc, char **argv)
{
	int i = 1, hold = -1;
	const char *only = NULL, *tty = NULL, *art = NULL, *device = "/dev/fb0";
	for (; i + 1 < argc && !strncmp(argv[i], "--", 2); i += 2) {
		if (!strcmp(argv[i], "--hold")) hold = atoi(argv[i + 1]) - 1;
		else if (!strcmp(argv[i], "--out")) tty = argv[i + 1];
		else if (!strcmp(argv[i], "--dev")) only = argv[i + 1];
		else if (!strcmp(argv[i], "--scene")) art = argv[i + 1];
		else if (!strcmp(argv[i], "--fb")) device = argv[i + 1];
		else return FAILED;
	}
	if (argc - i < 2 || argc - i > 20) { fprintf(stderr, "usage: thea-menu [--hold <item>] <title> <item>...\n"); return FAILED; }
	const char *title = argv[i++];
	char **item = argv + i;
	int count = argc - i, at = 0;
	out = tty ? fopen(tty, "w") : stdout;
	if (!out) return FAILED;

	long long held = 0;                          /* when the button on the hold item went down */
	int armed = -1;                              /* the item a press landed on: taken when released */
	if (art) picture(art, device);
	if (fb) ioctl(fileno(out), KDSETMODE, KD_GRAPHICS);       /* or the console draws over the picture */
	find_devices(only);
	draw(title, item, count, at, hold, -1);
	for (;;) {
		struct pollfd p[DEVICES];
		for (int k = 0; k < devs; k++) p[k] = (struct pollfd){ .fd = dev[k].fd, .events = POLLIN };
		int ready = poll(p, devs, held ? 100 : 1000);
		if (ready < 0) return FAILED;
		int redraw = 0;
		for (int k = 0; k < devs; k++) {
			if (!p[k].revents) continue;
			struct input_event e;
			ssize_t n;
			while ((n = read(dev[k].fd, &e, sizeof e)) == sizeof e) {
				int what = meaning(&dev[k], &e);
				if (what == UP || what == DOWN) {
					at = (at + (what == UP ? count - 1 : 1)) % count;
					held = 0;
					armed = -1;
					redraw = 1;
				} else if (what == PRESS) {
					armed = at;
					if (at == hold) { held = ms(); redraw = 1; }
				} else if (what == RELEASE) {
					/* a button still down from the menu before counts for nothing: only a press seen here */
					if (armed == at && at != hold) goto chosen;
					armed = -1;
					if (held) { held = 0; redraw = 1; }
				}
			}
			if ((n == 0 && !only) || (n < 0 && (p[k].revents & (POLLERR | POLLHUP)) && !only)) {
				close(dev[k].fd);                        /* unplugged */
				dev[k--] = dev[--devs];
				held = 0;
				redraw = 1;
				break;
			}
		}
		if (held) {
			long long t = ms() - held;
			if (t >= HOLD_MS) goto chosen;
			draw(title, item, count, at, hold, t * 100 / HOLD_MS);
		} else if (redraw)
			draw(title, item, count, at, hold, -1);
		if (!ready) {
			int before = devs;
			find_devices(only);
			if (devs != before && !held) draw(title, item, count, at, hold, -1);
		}
		/* a test file that has been read to its end has nothing more to say */
		if (only && ready && !held) usleep(20000);
	}
chosen:
	fprintf(out, "\033[2J\033[H");
	fflush(out);
	if (fb) ioctl(fileno(out), KDSETMODE, KD_TEXT);
	return at + 1;
}
