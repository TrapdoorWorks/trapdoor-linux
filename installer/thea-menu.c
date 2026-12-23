// SPDX-License-Identifier: MIT
/*
 * thea-menu: a menu on the TV for the installer, driven by a keyboard, a mouse or a gamepad.
 *
 *   thea-menu [--hold <item>] [--out <tty>] [--scene <picture>] [--fb <device>] [--dev <event file>] <title> <item> [<item>...]
 *
 *   thea-menu --progress [--scene <picture>] [--fb <device>] <title> <warning>
 *
 * The picture stays on the screen after a choice, so that nothing flashes between one screen and the next.
 * "thea-menu --text --out <tty>" gives the screen back to the text console.
 *
 * With --progress it shows how a long job is going instead: it reads the installer's output on standard input, shows the
 * step ("== ..."), a bar and the time left ("... N of M blocks (S s)" or "... files (S s)", S for the last 256), and ends on DONE or, after
 * "FAILED: ...", STOPPED. While a step has no figures a block moves along the bar over a running clock, so that it is seen
 * to be alive. A line "ASK" stops all drawing until the next step: a question is about to be put on the screen.
 * After a line "STOPPABLE", and until the next step, Esc or a button held down for two seconds makes the --stop <file>: the job
 * looks for that file and gives up. Only jobs that have nothing half-written say the word.
 * Without a picture the lines are passed on to --out as they come.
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
#include <errno.h>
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
	{0,0,0,0,0,0,0},{4,4,4,4,4,0,4},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{0,0,0,0,0,0,0},{24,25,2,4,8,19,3},{0,0,0,0,0,0,0},{4,4,8,0,0,0,0},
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
	static const uint32_t STOPS[] = { 0xdd2f25, 0xe6471a, 0xe66214, 0xe7810e, 0xe49a0a, 0xe3b709, 0xe3c908,
					   0xbfc910, 0xa4c31e, 0x5ea94b, 0x298488, 0x155fa4, 0x0a4cc3 };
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

static void present(void)
{
	for (unsigned j = 0; j < fbh; j++) {
		const uint32_t *from = canvas + (size_t)(j * SH / fbh) * SW;
		if (fbw == SW) memcpy(fb + (size_t)j * stride, from, SW * 4);
		else for (unsigned i = 0; i < fbw; i++) fb[(size_t)j * stride + i] = from[i * SW / fbw];
	}
}

static int too_short;      /* the hold item was only tapped */

static void paint(const char *title, char **item, int count, int at, int hold, int percent)
{
	memcpy(canvas, scene, SW * SH * 4);
	line("TRAPDOOR", 8, TOP + 22, 6, 0, 1);
	int y = words(title, 32, TOP + 90, 3, 0xaaa4b6) + 14;
	int gap = count > 5 ? 30 : 38;
	for (int i = 0; i < count; i++, y += gap) {
		if (i == at) box(LEFT + 24, y - 5 - gap / 13, WIDE - 48, gap - 1, i == hold ? 0xee4433 : 0xffaa22);
		int n = strlen(item[i]);
		line(item[i], n > 30 ? 30 : n, y, 3, i == at ? 0x0f0d14 : 0xf0eee6, 0);
	}
	if (percent >= 0) {
		box(LEFT + 60, TOP + HIGH - 48, WIDE - 120, 18, 0x39343f);
		box(LEFT + 60, TOP + HIGH - 48, (WIDE - 120) * percent / 100, 18, 0xee4433);
		line("keep holding", 12, TOP + HIGH - 24, 2, 0xf0eee6, 0);
	} else {
		const char *help = !devs ? "plug in a mouse, pad or keyboard" : at != hold ? "up and down, then press" :
				    too_short ? "too short: keep it held down" : "keep Enter or a button held down";
		line(help, strlen(help), TOP + HIGH - 30, 2, at == hold ? 0xffcc44 : 0x8c8698, 0);
	}
	present();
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

/* ---------------------------------------------------------------- how a long job is going */

enum { WORKING, DONE, STOPPED };

static const char *under;       /* a line at the foot of the screen while a job runs, and how much of it is held */
static int filled;

/* "seconds" is how long the step has run, "tick" moves the block along when there is no percentage */
static void job(const char *title, const char *step, int percent, int left, const char *note, int state, const char *said,
		int seconds, long long tick)
{
	if (!fb) return;
	ioctl(fileno(out), KDSETMODE, KD_GRAPHICS);      /* a question asked in between sets the console back */
	memcpy(canvas, scene, SW * SH * 4);
	line("TRAPDOOR", 8, TOP + 22, 6, 0, 1);
	words(title, 32, TOP + 90, 3, 0xaaa4b6);
	if (state == WORKING) {
		words(step, 32, TOP + 154, 3, 0xf0eee6);
		box(LEFT + 60, TOP + 232, WIDE - 120, 28, 0x39343f);
		if (percent >= 0) {
			char text[64];
			box(LEFT + 60, TOP + 232, (WIDE - 120) * percent / 100, 28, 0xffaa22);
			if (left < 0) snprintf(text, sizeof text, "%d%%", percent);
			else if (left < 90) snprintf(text, sizeof text, "%d%%   about %d seconds left", percent, (left + 9) / 10 * 10);
			else snprintf(text, sizeof text, "%d%%   about %d minutes left", percent, (left + 30) / 60);
			line(text, strlen(text), TOP + 274, 2, 0x8c8698, 0);
		} else {
			char text[32];
			int room = WIDE - 120 - 100, at = tick / 6 % (2 * room);           /* there and back */
			box(LEFT + 60 + (at < room ? at : 2 * room - at), TOP + 232, 100, 28, 0xffaa22);
			snprintf(text, sizeof text, "%d:%02d", seconds / 60, seconds % 60);
			line(text, strlen(text), TOP + 274, 2, 0x8c8698, 0);
		}
		words(note, 44, TOP + HIGH - 62, 2, 0xffcc44);
		if (under) {
			if (filled > 0) box(LEFT + 60, TOP + HIGH - 36, (WIDE - 120) * filled / 100, 24, 0x772222);
			line(under, strlen(under), TOP + HIGH - 31, 2, filled >= 0 ? 0xf0eee6 : 0x8c8698, 0);
		}
	} else {
		const char *big = state == DONE ? "DONE" : "STOPPED";
		line(big, strlen(big), TOP + 150, 9, state == DONE ? 0x77cc55 : 0xee4433, 0);
		words(said, 44, TOP + 244, 2, 0xf0eee6);
		line("press a button", 14, TOP + HIGH - 30, 2, 0x8c8698, 0);
	}
	present();
}

/* the next line of standard input: 1 with a line, 0 when none has come within "wait" ms, -1 at the end */
static int next_line(char *l, size_t size, int wait)
{
	static char held[512];
	static size_t n;
	static int ended;
	for (;;) {
		char *end = memchr(held, '\n', n);
		if (end || n == sizeof held || (ended && n)) {
			size_t len = end ? (size_t)(end - held) : n, used = end ? len + 1 : len;
			snprintf(l, size, "%.*s", (int)len, held);
			memmove(held, held + used, n -= used);
			return 1;
		}
		if (ended) return -1;
		struct pollfd p = { .fd = 0, .events = POLLIN };
		if (poll(&p, 1, wait) == 0) return 0;
		ssize_t got = read(0, held + n, sizeof held - n);
		if (got > 0) n += got; else ended = 1;
	}
}

#define STOP_MS 2000

/* 0 to 100 while a button is held, 100 when it has been held long enough, -1 when none is */
static int stop_button(long long *held, const char *only)
{
	static long long looked;
	if (ms() - looked > 1000) { find_devices(only); looked = ms(); }
	for (int k = 0; k < devs; k++) {
		struct input_event e;
		ssize_t n;
		while ((n = read(dev[k].fd, &e, sizeof e)) == sizeof e) {
			int what = meaning(&dev[k], &e);
			if (e.type == EV_KEY && e.code == KEY_ESC && e.value != 2) what = e.value ? PRESS : RELEASE;
			if (what == PRESS && !*held) *held = ms();
			else if (what == RELEASE) *held = 0;
		}
		if (n <= 0 && !only && n < 0 && errno != EAGAIN) {      /* unplugged */
			close(dev[k].fd);
			dev[k--] = dev[--devs];
			*held = 0;
		}
	}
	if (!*held) return -1;
	long long t = ms() - *held;
	return t >= STOP_MS ? 100 : t * 100 / STOP_MS;
}

static void let_go_of_devices(void)
{
	while (devs) close(dev[--devs].fd);     /* a question may come next, and needs them */
}

/* follows the installer's output until it ends; the full text is for the log, this shows only what matters */
static void follow(const char *title, const char *note, const char *stop, const char *only)
{
	char l[256], step[128] = "starting", said[200] = "";
	int percent = -1, left = -1, state = WORKING, asked = 0, got;
	long long began = ms(), held = 0;
	int stoppable = 0, dirty = 1, holding = -1;
	for (;;) {
		if (stoppable == 1) {
			int now = stop_button(&held, only);
			if (now != holding) { holding = now; dirty = 1; }
			if (now == 100) {
				FILE *f = fopen(stop, "w");
				if (f) fclose(f);
				stoppable = 2;                  /* asked: wait for the job to say so */
				let_go_of_devices();
				dirty = 1;
			}
		}
		if (fb && !asked && (dirty || percent < 0)) {
			under = stoppable == 2 ? "stopping" : stoppable != 1 ? NULL : holding >= 0 ? "keep holding to stop" : "to stop, hold Esc or a button";
			filled = stoppable == 1 ? holding : -1;
			job(title, step, percent, left, note, WORKING, said, (ms() - began) / 1000, ms() - began);
			dirty = 0;
		}
		/* with nothing to animate or watch, sleep until something is said */
		got = next_line(l, sizeof l, fb && !asked && stoppable == 1 ? 100 : fb && !asked && percent < 0 ? 200 : -1);
		if (got < 0) break;
		if (!got) continue;
		dirty = 1;
		if (!fb) { fprintf(out, "%s\n", l); fflush(out); continue; }
		l[strcspn(l, "\r")] = 0;
		unsigned done, all, seconds;
		const char *colon = strstr(l, ": ");
		if (!strncmp(l, "== ", 3)) {
			snprintf(step, sizeof step, "%.127s", l + 3);
			percent = left = -1;
			asked = stoppable = 0;
			held = 0;
			holding = -1;
			let_go_of_devices();
			began = ms();
		} else if (!strcmp(l, "STOPPABLE")) {
			stoppable = stop != NULL;
		} else if (!strcmp(l, "ASK")) {
			asked = 1;
		} else if (!strncmp(l, "FAILED: ", 8)) {
			snprintf(said, sizeof said, "what failed: %.100s. your machine can still be recovered. send install.log from the stick.", l + 8);
			state = STOPPED;
		} else if (!strncmp(l, "DONE. ", 6)) {
			if (state != STOPPED) { snprintf(said, sizeof said, "%.199s", l + 6); state = DONE; }
		} else if (colon && (sscanf(colon + 2, "%u of %u blocks (%u s)", &done, &all, &seconds) == 3 ||
				      sscanf(colon + 2, "%u of %u files (%u s)", &done, &all, &seconds) == 3) && all && done <= all) {
			percent = done * 100ULL / all;
			left = done && done < all && seconds ? (int)((unsigned long long)seconds * (all - done) / 256) : -1;
		}
	}
	if (state == WORKING) { snprintf(said, sizeof said, "it ended early. send install.log from the stick."); state = STOPPED; }
	let_go_of_devices();
	under = NULL;
	if (fb) job(title, step, percent, left, note, state, said, 0, 0);
}

int main(int argc, char **argv)
{
	int i = 1, hold = -1;
	if (argc == 4 && !strcmp(argv[1], "--text") && !strcmp(argv[2], "--out")) {
		FILE *tty = fopen(argv[3], "w");
		if (!tty) return FAILED;
		ioctl(fileno(tty), KDSETMODE, KD_TEXT);
		return 0;
	}
	const char *only = NULL, *tty = NULL, *art = NULL, *device = "/dev/fb0", *stop = NULL;
	int progress = argc > 1 && !strcmp(argv[1], "--progress");
	if (progress) i = 2;
	for (; i + 1 < argc && !strncmp(argv[i], "--", 2); i += 2) {
		if (!strcmp(argv[i], "--hold")) hold = atoi(argv[i + 1]) - 1;
		else if (!strcmp(argv[i], "--out")) tty = argv[i + 1];
		else if (!strcmp(argv[i], "--dev")) only = argv[i + 1];
		else if (!strcmp(argv[i], "--stop")) stop = argv[i + 1];
		else if (!strcmp(argv[i], "--scene")) art = argv[i + 1];
		else if (!strcmp(argv[i], "--fb")) device = argv[i + 1];
		else return FAILED;
	}
	if (argc - i < 2 || argc - i > 20) { fprintf(stderr, "usage: thea-menu [--hold <item>] <title> <item>...\n"); return FAILED; }
	if (progress) {
		if (art) picture(art, device);
		/* never give up: the job writing to this pipe would be cut off with it */
		out = tty ? fopen(tty, "w") : NULL;
		if (!out) out = stdout;
		follow(argv[i], argv[i + 1], stop, only);
		return 0;
	}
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
					too_short = 0;
					redraw = 1;
				} else if (what == PRESS) {
					armed = at;
					too_short = 0;
					if (at == hold) { held = ms(); redraw = 1; }
				} else if (what == RELEASE) {
					/* a button still down from the menu before counts for nothing: only a press seen here */
					if (armed == at && at != hold) goto chosen;
					armed = -1;
					if (held) { held = 0; too_short = 1; redraw = 1; }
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
	return at + 1;
}
