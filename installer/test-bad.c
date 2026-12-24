/* test-bad: does an install work whatever blocks are bad?
 *
 *   test-bad fit [trials]                      random bad blocks against the installer's placement, checked by rules
 *                                              written down again here, not taken from it
 *   test-bad pattern <seed>                    print one pattern of bad blocks that an install must accept
 *   test-bad read <chip> <image> <stream> <list>   read a pretend chip after an install, the way the machine would
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static jmp_buf refused;
#define main thea_install_main
#define exit(c) longjmp(refused, 1)
#include "thea-install.c"
#undef exit
#undef main

/* what the machine needs, stated on its own: boot0 in 0, 2, 4 or 6; U-Boot whole at 480 or at 496; the startup image in
 * 64..479 and the file system in 512..4091, both read in order; 160 good blocks left over for the file system */
#define KEEP 160

static unsigned rnd(unsigned n) { return (unsigned)(random() % n); }

static void pattern(uint8_t *b)
{
	memset(b, 0, BLOCKS);
	for (unsigned n = rnd(40); n; n--) b[rnd(BLOCKS)] = 1;                      /* anywhere */
	if (!rnd(2)) for (unsigned k = 0; k < 4; k++) b[2 * k] |= !rnd(2);          /* boot0 */
	if (!rnd(2)) for (unsigned n = 1 + rnd(3); n; n--) b[480 + rnd(32)] = 1;    /* U-Boot */
	if (!rnd(4)) b[64] = 1;                                                     /* the edges of the areas */
	if (!rnd(4)) b[479] = 1;
	if (!rnd(4)) b[512] = 1;
	if (!rnd(4)) b[4091] = 1;
	if (!rnd(6)) for (unsigned at = rnd(BLOCKS - 64), n = 2 + rnd(62); n; n--) b[at + n] = 1;   /* a run of them */
}

static unsigned good(unsigned a, unsigned z)
{
	unsigned n = 0;
	for (unsigned b = a; b < z; b++) n += !bad[b];
	return n;
}

static int whole(unsigned first, unsigned size)
{
	return good(first, first + size) == size;
}

/* the blocks of an area of the image, in order, against what the chip gets in the good blocks of that area */
static int in_order(const uint8_t *has, unsigned a, unsigned z)
{
	unsigned want = a;
	for (unsigned b = a; b < z; b++) {
		if (source[b] == NONE) continue;
		while (want < z && !has[want]) want++;
		if (bad[b] || want == z || source[b] != want) return 0;
		want++;
	}
	while (want < z && !has[want]) want++;
	return want == z;
}

#define BROKEN(what) do { fprintf(out, "trial %u: %s\n", t, what); return 1; } while (0)

static int fit_trials(unsigned trials)
{
	static uint8_t has[BLOCKS];
	unsigned taken = 0, turned_down = 0;
	FILE *out = fdopen(dup(1), "w");
	if (!freopen("/dev/null", "w", stdout) || !freopen("/dev/null", "w", stderr)) return 2;
	for (unsigned t = 0; t < trials; t++) {
		srandom(t + 1);
		memset(has, 0, sizeof has);
		/* sizes: usually as a real image is, sometimes nearly filling the area, so that running out is tried too */
		unsigned stream = rnd(4) ? 200 + rnd(150) : 395 + rnd(22), uboot = 1 + rnd(16);
		unsigned data = rnd(4) ? 2000 + rnd(700) : DATA_BLOCKS - KEEP - rnd(60);
		for (unsigned k = 0; k < 4; k++) has[2 * k] = 1;
		memset(has + 64, 1, stream);
		memset(has + 480, 1, uboot);
		memset(has + 496, 1, uboot);
		memset(has + 512, 1, data);
		pattern(bad);

		int boot0 = !bad[0] || !bad[2] || !bad[4] || !bad[6];
		int must = boot0 && (whole(480, uboot) || whole(496, uboot)) && good(64, 480) >= stream && good(512, 4092) >= data + KEEP;
		int did = 0;
		if (!setjmp(refused)) { fit_ours(has); did = 1; }
		if (did != must) BROKEN(did ? "accepted a machine it cannot work on" : "refused a machine it could work on");
		if (!did) { turned_down++; continue; }
		taken++;
		for (unsigned b = 0; b < BLOCKS; b++) {
			if (bad[b] && source[b] != NONE) BROKEN("data goes to a bad block");
			if ((b < 8 || (b >= 480 && b < 512)) && source[b] != (has[b] && !bad[b] ? b : NONE))
				BROKEN("boot0 or U-Boot is not where the machine looks");
		}
		if (!in_order(has, 64, 480)) BROKEN("the startup image is not all there, in order");
		if (!in_order(has, 512, 4092)) BROKEN("the file system is not all there, in order");
	}
	fprintf(out, "%u patterns of bad blocks: %u installed, %u rightly refused\n", trials, taken, turned_down);
	return 0;
}

static void print_pattern(unsigned seed)
{
	static uint8_t b[BLOCKS];
	srandom(seed);
	do pattern(b);                                                              /* one that leaves a way to start */
	while ((b[0] && b[2] && b[4] && b[6]) || (memchr(b + 480, 1, 16) && memchr(b + 496, 1, 16)));
	for (unsigned i = 0; i < BLOCKS; i++)
		if (b[i]) printf("%u\n", i);
}

static void load(FILE *f, unsigned b, uint8_t *raw)
{
	if (fseeko(f, (off_t)b * BLOCK_RAW, SEEK_SET) || fread(raw, 1, BLOCK_RAW, f) != BLOCK_RAW) { puts("cannot read"); exit(2); }
}

static int filled(const uint8_t *raw, int byte)
{
	for (unsigned i = 0; i < BLOCK_RAW; i++)
		if (raw[i] != byte) return 0;
	return 1;
}

static int same_block(FILE *a, unsigned x, FILE *b, unsigned y)
{
	static uint8_t p[BLOCK_RAW], q[BLOCK_RAW];
	load(a, x, p);
	load(b, y, q);
	return !memcmp(p, q, BLOCK_RAW);
}

#define WRONG(...) do { printf(__VA_ARGS__); putchar('\n'); return 1; } while (0)

static int read_chip(const char *chip_name, const char *image_name, const char *stream_name, const char *list)
{
	static uint8_t raw[BLOCK_RAW], plain[THEA_RAW176], got[64u << 20], want[64u << 20];
	FILE *c = fopen(chip_name, "rb"), *img = fopen(image_name, "rb"), *s = fopen(stream_name, "rb"), *l = fopen(list, "r");
	if (!c || !img || !s || !l) WRONG("cannot open");
	thea_nand_init();
	static uint8_t is_bad[BLOCKS];
	for (unsigned b; fscanf(l, "%u", &b) == 1; ) {
		is_bad[b] = 1;
		load(c, b, raw);
		if (!filled(raw, 0)) WRONG("bad block %u is not marked, or was written", b);
	}

	unsigned k;
	for (k = 0; k < 8 && !(!is_bad[k] && same_block(c, k, img, 0)); k += 2);
	if (k == 8) WRONG("no boot0");

	int copies = 0;                                                             /* a U-Boot copy, whole */
	for (unsigned at = 480; at <= 496; at += 16) {
		unsigned i = 0;
		while (i < 16) {
			load(img, 480 + i, raw);
			if (filled(raw, 0xff)) { i = 16; break; }
			if (!same_block(c, at + i, img, 480 + i)) break;
			i++;
		}
		copies += i == 16;
	}
	if (!copies) WRONG("no whole copy of U-Boot");

	/* the startup image, as U-Boot reads it: from block 64, taking blocks whose tag carries the next number */
	size_t len = fread(want, 1, sizeof want, s), have = 0;
	unsigned seq = 0;
	for (unsigned b = 64; b < 480 && have < len; b++) {
		load(c, b, raw);
		if (thea_page_decode176(raw, 0, plain) < 0) continue;
		const uint8_t *tag = plain + THEA_DATA_SIZE;
		if (tag[0] != 0xff || tag[1] != 0x54 || tag[4] != 0x41 || (unsigned)(tag[2] << 8 | tag[3]) != seq) continue;
		for (unsigned p = 0; p < PPB && have < len; p++) {
			if (thea_page_decode176(raw + p * THEA_RAW176, b * PPB + p, plain) < 0) WRONG("startup block %u does not read", b);
			memcpy(got + have, plain, CHUNK);
			have += CHUNK;
		}
		seq++;
	}
	if (have < len || memcmp(got, want, len)) WRONG("the startup image does not come back");

	unsigned from = 512, spare = 0;                                             /* the file system, block after block */
	for (unsigned b = 512; b < 4092; b++) {
		if (is_bad[b]) continue;
		load(c, b, raw);
		if (filled(raw, 0xff)) { spare++; continue; }
		for (; from < 4092; from++) {
			load(img, from, raw);
			if (!filled(raw, 0xff)) break;
		}
		if (from == 4092 || !same_block(c, b, img, from)) WRONG("block %u does not hold the next of the file system", b);
		from++;
	}
	for (; from < 4092; from++) {
		load(img, from, raw);
		if (!filled(raw, 0xff)) WRONG("part of the file system is missing");
	}
	if (spare < KEEP) WRONG("only %u spare blocks", spare);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "fit")) return fit_trials(argc > 2 ? atoi(argv[2]) : 20000);
	if (argc == 3 && !strcmp(argv[1], "pattern")) { print_pattern(atoi(argv[2])); return 0; }
	if (argc == 6 && !strcmp(argv[1], "read")) return read_chip(argv[2], argv[3], argv[4], argv[5]);
	fputs("usage: test-bad fit [trials] | pattern <seed> | read <chip> <image> <stream> <list>\n", stderr);
	return 2;
}
