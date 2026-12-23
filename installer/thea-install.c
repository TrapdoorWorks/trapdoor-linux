// SPDX-License-Identifier: Dual MIT/GPL
/*
 * thea-install: the NAND writing the installer needs. It runs in the installer ramdisk (installer/init).
 *
 *   thea-install [options] scan <list>             find this machine's bad blocks and write them to a file
 *   thea-install [options] check <boot.stream>     the stream is whole and fits this machine; writes nothing
 *   thea-install [options] wipe                    erase every block that is not listed as bad
 *   thea-install [options] raw <block> <image>     write a page image (boot0, U-Boot) at a block, and verify it
 *   thea-install [options] stream <boot.stream>    write the startup image from block 64, around bad blocks
 *   thea-install [options] backup <chip image>     read the whole chip into a new image, bit errors corrected
 *   thea-install [options] fits <chip image>       can this whole-chip image be restored here? writes nothing
 *   thea-install [options] restore <chip image>    write it to the (wiped) chip, every block verified, boot0 last
 *   thea-install image <out> <boot0> <u-boot> <boot.stream> <ubi image> [files]   put the one image together (by the build)
 *
 * For updating a machine without erasing it, the image may carry the same Linux once more, as a squashfs behind the chip's
 * data: <files>, then "THEAROOT" and its length.
 *   thea-install payload <chip image>         where that is in the file: "offset length"
 *   thea-install check-kernel <chip image>    would the image's kernel and startup files fit here? writes nothing
 *   thea-install kernel <chip image>          write only those
 *   thea-install merge <new> <old> <dest>     make <dest> a copy of <new>, sharing the files that <old> already has
 *
 * A chip image is 4096 blocks of raw 2176-byte pages. Blocks that are all zeros in it (bad where it was taken) or all
 * 0xFF are not written. Data the image has for a block that is bad here moves to a spare one.
 * --bad <file>    bad blocks: numbers, "#" starts a comment. They are never erased or written; blocks that fail here are
 *                 added to the file. Required by check, wipe, raw and stream; scan takes it as extra blocks.
 * A block that carries a bad mark (thea_mark.h) is never erased, listed or not.
 * --chip <file>   use a file of raw pages in place of the chip (for tests on a PC)
 *
 * Needs thea_nand_blk with install=1 (debugfs raw176 and update176).
 * Build: gcc -O2 -Wall -static -Ikernel/nand/ftl -o thea-install installer/thea-install.c kernel/nand/ftl/thea_nand.c
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "thea_mark.h"
#include "thea_nand.h"

#define BLOCKS     4096u
#define PEB        (64u * THEA_DATA_SIZE)        /* a block's worth of the file system */
#define SPARE      160u                          /* blocks UBI keeps back for ones that fail later, and then some */
#define FIRST      64u                           /* the startup area */
#define END        480u                          /* U-Boot starts here */
#define DATA_FIRST  512u                         /* the file system's area: thea_nand_blk's mtd_first and mtd_nblocks */
#define DATA_BLOCKS 3580u
#define PPB        64u
#define CHUNK      1024u
#define PER_BLOCK  (PPB * CHUNK)
#define BLOCK_RAW  (PPB * THEA_RAW176)
#define TRIES      2
#define READS      24                            /* reads of one page before a difference counts */
#define STRAY      8                             /* zero bits an erased page may show */
#define VOTES      5                             /* reads that decide a page with no usable error correction */
#define WEAK       4                             /* bits a restored page may differ by: well within what the stock system corrects */

static uint8_t bad[BLOCKS];
static const char *bad_file, *chip;
static int rfd = -1, wfd = -1;

static void die(const char *what) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }

/* seconds, for the timings in the log: they say where a slow run spends its time */
static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* after every 256th block: how far, and how long those 256 took */
static void progress(const char *what, unsigned b, double *since)
{
	if (b % 256 != 255) return;
	double t = now();
	printf("%s: %u of %u blocks (%.0f s)\n", what, b + 1, BLOCKS, t - *since);
	fflush(stdout);
	*since = t;
}

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
	uint32_t c = 0xffffffffu;
	while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1)); }
	return ~c;
}
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void load_bad(void)
{
	char line[256];
	FILE *f = bad_file ? fopen(bad_file, "r") : NULL;
	if (!f) die("no list of bad blocks (--bad)");
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "#")] = 0;
		for (char *s = strtok(line, " \t\r\n,"); s; s = strtok(NULL, " \t\r\n,")) {
			char *e;
			unsigned long b = strtoul(s, &e, 10);
			if (*e || b >= BLOCKS) die("the list of bad blocks has something that is not a block number");
			bad[b] = 1;
		}
	}
	fclose(f);
}

static void remember_bad(unsigned b)
{
	FILE *f = fopen(bad_file, "a");
	bad[b] = 1;
	printf("block %u failed: added to the bad blocks\n", b);
	if (f) { fprintf(f, "\n%u  # failed during an install\n", b); fclose(f); }
}

static void open_chip(void)
{
	rfd = open(chip ? chip : "/sys/kernel/debug/thea_nand/raw176", O_RDONLY);
	wfd = open(chip ? chip : "/sys/kernel/debug/thea_nand/update176", O_WRONLY);
	if (rfd < 0 || wfd < 0) die("cannot open the NAND (debugfs mounted? driver loaded?)");
}

static int read_page(unsigned b, unsigned p, uint8_t *out)
{
	return pread(rfd, out, THEA_RAW176, (off_t)(b * PPB + p) * THEA_RAW176) == THEA_RAW176 ? 0 : -1;
}

/* a page that cannot be read counts as marked */
static int marked(unsigned b)
{
	static const unsigned pages[] = THEA_MARK_PAGES;
	static uint8_t got[THEA_RAW176];
	for (unsigned i = 0; i < sizeof pages / sizeof *pages; i++)
		if (read_page(b, pages[i], got) || thea_page_marked(got)) return 1;
	return 0;
}

/* one write of a whole block erases it and programs it; all 0xFF only erases */
static int write_block(unsigned b, const uint8_t *raw)
{
	return pwrite(wfd, raw, BLOCK_RAW, (off_t)b * BLOCK_RAW) == BLOCK_RAW ? 0 : -1;
}

static int matches(unsigned b, const uint8_t *want)
{
	static uint8_t got[THEA_RAW176];
	for (unsigned p = 0; p < PPB; p++) {
		int r = 0;
		for (; r < READS; r++)
			if (!read_page(b, p, got) && !memcmp(got, want + p * THEA_RAW176, THEA_RAW176)) break;
		if (r == READS) return 0;
	}
	return 1;
}

static int erased(unsigned b)
{
	static uint8_t got[THEA_RAW176];
	for (unsigned p = 0; p < PPB; p++) {
		unsigned zeros = 0;
		if (read_page(b, p, got)) return 0;
		for (unsigned i = 0; i < THEA_RAW176; i++) zeros += __builtin_popcount(got[i] ^ 0xff);
		if (zeros > STRAY) return 0;
	}
	return 1;
}

static int erase(unsigned b)
{
	static uint8_t ff[BLOCK_RAW];
	memset(ff, 0xff, sizeof ff);
	if (marked(b)) return -1;
	for (int t = 0; t < TRIES; t++)
		if (!write_block(b, ff) && erased(b)) return 0;
	return -1;
}

static int put(unsigned b, const uint8_t *raw)
{
	if (marked(b)) return -1;
	for (int t = 0; t < TRIES; t++)
		if (!write_block(b, raw) && matches(b, raw)) return 0;
	return -1;
}

/* the whole stream, read and checked */
static uint8_t stream[(END - FIRST) * PER_BLOCK + 1];
static size_t check_stream(size_t total);
static size_t load_stream(const char *file)
{
	FILE *f = fopen(file, "rb");
	if (!f) die("cannot open the startup image");
	size_t total = fread(stream, 1, sizeof stream, f);
	fclose(f);
	return check_stream(total);
}

static size_t check_stream(size_t total)
{
	if (total > (END - FIRST) * PER_BLOCK) die("the startup image is larger than the startup area");
	if (total <= CHUNK || memcmp(stream, "THEABOOT", 8) || le32(stream + 8) != 1 || le32(stream + 16) != total)
		die("not a startup image, or cut short");
	if (crc32_of(stream + CHUNK, total - CHUNK) != le32(stream + 20)) die("the startup image's checksum is wrong");

	unsigned need = (total + PER_BLOCK - 1) / PER_BLOCK, usable = 0;
	for (unsigned b = FIRST; b < END; b++) usable += !bad[b];
	printf("startup image: %u blocks; %u good blocks in %u..%u\n", need, usable, FIRST, END - 1);
	if (usable < need) die("not enough good blocks for the startup image");
	return total;
}

static void build_block(size_t total, unsigned seq, uint8_t *raw)
{
	const uint8_t tag[8] = { 0xff, 0x54, seq >> 8, seq & 255, 0x41, 0, 0, 0 };
	uint8_t data[THEA_DATA_SIZE];
	for (unsigned p = 0; p < PPB; p++) {
		size_t off = (size_t)seq * PER_BLOCK + p * CHUNK;
		memset(data, 0xff, sizeof data);
		if (off < total) memcpy(data, stream + off, total - off < CHUNK ? total - off : CHUNK);
		thea_page_encode176(data, tag, p, raw + p * THEA_RAW176);
	}
}

/* a block that is passed over must not look like part of the image to the boot loader */
static void hide(unsigned b)
{
	static uint8_t page[THEA_RAW176], plain[THEA_RAW176];
	if (read_page(b, 0, page) || thea_page_decode176(page, 0, plain) < 0) return;
	if (plain[THEA_DATA_SIZE] != 0xff || plain[THEA_DATA_SIZE + 1] != 0x54) return;
	if (erase(b)) die("a bad block holds an old startup image and cannot be erased");
}

static void write_stream(size_t total)
{
	static uint8_t raw[BLOCK_RAW];
	unsigned need = (total + PER_BLOCK - 1) / PER_BLOCK, seq = 0, b;
	for (b = FIRST; b < END && seq < need; b++) {
		if (bad[b]) { hide(b); continue; }
		build_block(total, seq, raw);
		if (!put(b, raw)) { seq++; continue; }
		remember_bad(b);
		erase(b);
		hide(b);
	}
	if (seq < need) die("ran out of good blocks");
	printf("startup image written and verified: %u blocks, the last is %u\n", seq, b - 1);
}

static void write_raw(unsigned first, const char *file)
{
	FILE *f = fopen(file, "rb");
	if (!f) die("cannot open the image");
	static uint8_t img[16 * BLOCK_RAW + 1];
	memset(img, 0xff, sizeof img);
	size_t len = fread(img, 1, sizeof img, f);
	fclose(f);
	if (!len || len > 16 * BLOCK_RAW || len % THEA_RAW176) die("not a page image");
	unsigned n = (len + BLOCK_RAW - 1) / BLOCK_RAW;
	if (first + n > BLOCKS) die("the image does not fit there");
	/* a page image sits at fixed blocks: with a bad one among them this place cannot be used */
	for (unsigned i = 0; i < n; i++)
		if (bad[first + i]) die("a block there is bad");
	for (unsigned i = 0; i < n; i++)
		if (put(first + i, img + i * BLOCK_RAW)) { remember_bad(first + i); die("the image was not written"); }
	printf("%s written and verified at blocks %u..%u\n", file, first, first + n - 1);
}

static void wipe(void)
{
	unsigned done = 0, skipped = 0, failed = 0;
	double start = now(), since = start;
	/* block 0 goes first: without a boot0 the machine falls back to FEL, so a stopped install can always be run again */
	for (unsigned b = 0; b < BLOCKS; b++) {
		if (bad[b]) { skipped++; continue; }
		if (erase(b)) { remember_bad(b); failed++; } else done++;
		progress("erasing", b, &since);
	}
	printf("erased %u blocks, left %u bad ones alone, %u failed\n", done, skipped, failed);
	printf("time: %.0f s erasing\n", now() - start);
}

/* what a block of a chip image holds */
enum { EMPTY, ZEROS, DATA };
static int kind(const uint8_t *raw)
{
	unsigned i = 0, z = 0;
	while (i < BLOCK_RAW && raw[i] == 0xff) i++;
	if (i == BLOCK_RAW) return EMPTY;
	while (z < BLOCK_RAW && !raw[z]) z++;
	return z == BLOCK_RAW ? ZEROS : DATA;
}

#define CHIP_BYTES ((off_t)BLOCKS * BLOCK_RAW)

/* the length of the files carried behind the chip's data, or 0 */
static uint64_t payload_length(FILE *f)
{
	uint8_t t[16];
	uint64_t n = 0;
	if (fseeko(f, -16, SEEK_END) || ftello(f) < CHIP_BYTES || fread(t, 1, 16, f) != 16 || memcmp(t, "THEAROOT", 8)) return 0;
	for (int i = 7; i >= 0; i--) n = n << 8 | t[8 + i];
	return !fseeko(f, 0, SEEK_END) && (uint64_t)(ftello(f) - CHIP_BYTES - 16) == n ? n : 0;
}

static FILE *open_image(const char *file)
{
	FILE *f = fopen(file, "rb");
	if (!f) die("cannot open the image");
	if (fseeko(f, 0, SEEK_END) || (ftello(f) != CHIP_BYTES && !payload_length(f)) || fseeko(f, 0, SEEK_SET))
		die("not a whole-chip image of 2176-byte pages");
	return f;
}

static void image_block(FILE *f, unsigned b, uint8_t *raw)
{
	if (fseeko(f, (off_t)b * BLOCK_RAW, SEEK_SET) || fread(raw, 1, BLOCK_RAW, f) != BLOCK_RAW) die("cannot read the image");
}

/* ---------------------------------------------------------------- fitting an image around this machine's bad blocks
 *
 * The stock system finds its data by the tags on the pages, not by where a block sits, and works in pairs (even block and
 * the odd one after it). So data that the image has for a pair with a bad block here moves to a spare pair. Below block 60
 * things sit at fixed places (boot0, the boot package) and exist in several copies: a copy with a bad block is left out. */
#define FIXED      60u
#define NONE       0xffffu

static uint16_t source[BLOCKS];                  /* which block of the image goes to each block of the chip */

/* a block of the image that carries only the mark of a free pair */
static int free_marker(const uint8_t *raw)
{
	static uint8_t plain[THEA_RAW176];
	return thea_page_decode176(raw, 0, plain) >= 0 && !memcmp(plain + THEA_DATA_SIZE + 1, "UUUU", 4);
}

static void copies_left(const uint8_t *has, unsigned first, unsigned size, unsigned step, unsigned count, const char *what)
{
	for (unsigned c = 0; c < count; c++) {
		unsigned i = 0;
		while (i < size && has[first + c * step + i] && !bad[first + c * step + i]) i++;
		if (i == size) return;
	}
	printf("no whole copy of %s is left on good blocks\n", what);
	die("this image cannot be restored on this machine");
}

/* Our own layout (an image of Linux, or a backup of a machine running it). boot0 and U-Boot sit at fixed places with
 * copies. The startup image and the file system are read block after block passing over bad ones, so they close up. */
static int our_layout(FILE *f)
{
	static uint8_t raw[BLOCK_RAW], plain[THEA_RAW176];
	for (unsigned b = FIRST; b < FIRST + 8; b++) {
		image_block(f, b, raw);
		if (kind(raw) != DATA) continue;
		return thea_page_decode176(raw, 0, plain) >= 0 && plain[THEA_DATA_SIZE] == 0xff && plain[THEA_DATA_SIZE + 1] == 0x54;
	}
	return 0;
}

static unsigned close_up(const uint8_t *has, unsigned first, unsigned end, unsigned spare, const char *what)
{
	unsigned to = first, n = 0;
	for (unsigned b = first; b < end; b++) {
		if (!has[b]) continue;
		while (to < end && bad[to]) to++;
		if (to >= end) { printf("not enough good blocks for %s\n", what); die("this image cannot be restored on this machine"); }
		source[to++] = b;
		n++;
	}
	unsigned room = 0;
	for (; to < end; to++) room += !bad[to];
	if (room < spare) { printf("not enough good blocks for %s\n", what); die("this image cannot be restored on this machine"); }
	return n;
}

static void fit_ours(const uint8_t *has)
{
	unsigned boot0 = 0, size = 0;
	for (unsigned b = 0; b < 8; b += 2) boot0 += has[b] && !bad[b];
	if (!boot0) die("no block is left for boot0");
	while (size < 16 && has[END + size]) size++;
	if (size) copies_left(has, END, size, 16, 2, "U-Boot");
	for (unsigned b = 0; b < BLOCKS; b++) source[b] = NONE;
	for (unsigned b = 0; b < BLOCKS; b++)
		if (has[b] && !bad[b] && (b < 8 || (b >= END && b < DATA_FIRST))) source[b] = b;
	close_up(has, FIRST, END, 0, "the startup image");
	close_up(has, DATA_FIRST, DATA_FIRST + DATA_BLOCKS, SPARE, "Linux");
	/* a stored bad-block table belongs to the machine it was made on: it is not restored */
}

static char fits_line[100];

static void fit(FILE *f)
{
	static uint8_t raw[BLOCK_RAW], has[BLOCKS], spare[BLOCKS / 2];
	static const unsigned pages[] = THEA_MARK_PAGES;
	unsigned data = 0, moved = 0, wrong = 0;
	for (unsigned b = 0; b < BLOCKS; b++) {
		image_block(f, b, raw);
		int k = kind(raw);
		has[b] = k == DATA;
		source[b] = NONE;
		if (b >= FIXED && !(b & 1)) spare[b / 2] = k == EMPTY ? 2 : k == DATA && free_marker(raw) ? 1 : 0;
		if (b >= FIXED && (b & 1)) {             /* a pair is spare if both halves hold nothing, or the even one says so */
			if (spare[b / 2] == 2 && k != EMPTY) spare[b / 2] = 0;
		}
		if (k != DATA) continue;
		/* data that reads as a bad mark could never be erased again */
		for (unsigned i = 0; i < sizeof pages / sizeof *pages; i++)
			if (thea_page_marked(raw + pages[i] * THEA_RAW176)) { printf("block %u of the image looks like a bad mark\n", b); wrong++; break; }
	}
	image_block(f, 0, raw);
	if (kind(raw) != DATA) die("the image has nothing in block 0");
	if (wrong) die("this image cannot be restored on this machine");

	if (our_layout(f)) {
		fit_ours(has);
		for (unsigned b = 0; b < BLOCKS; b++) data += source[b] != NONE;
		snprintf(fits_line, sizeof fits_line, "the image fits: %u blocks to write", data);
		return;
	}

	for (unsigned b = 0; b < BLOCKS; b++)
		if (has[b] && !bad[b]) source[b] = b;

	/* the fixed area: enough copies must survive */
	int in_boot0 = 0, in_package = 0;
	for (unsigned b = 0; b < 8; b++) in_boot0 |= bad[b] && has[b];
	for (unsigned b = 8; b < 58; b++) in_package |= bad[b] && has[b];
	if (in_boot0) {
		unsigned boot0 = 0;
		for (unsigned b = 0; b < 8; b += 2) boot0 += has[b] && !bad[b];
		if (!boot0) die("no block is left for boot0");
	}
	if (in_package) copies_left(has, 8, 10, 10, 5, "the boot package");
	if ((bad[58] && has[58]) || (bad[59] && has[59])) die("block 58 or 59 is bad, and what they hold cannot move");

	for (unsigned b = FIXED; b < BLOCKS; b += 2) {
		if (!bad[b] && !bad[b + 1]) continue;
		if (spare[b / 2] || (!has[b] && !has[b + 1])) {           /* nothing to save: leave both unwritten */
			source[b] = source[b + 1] = NONE;
			continue;
		}
		unsigned to = 0;
		for (int want = 2; want && !to; want--)
			for (unsigned t = FIXED; t < BLOCKS; t += 2)
				if (spare[t / 2] == want && !bad[t] && !bad[t + 1]) { to = t; break; }
		if (!to) die("there is no spare pair of blocks left to move data into");
		spare[to / 2] = 0;
		source[b] = source[b + 1] = NONE;
		source[to] = has[b] ? b : NONE;
		source[to + 1] = has[b + 1] ? b + 1 : NONE;
		printf("block %u or %u is bad here: their data goes to blocks %u and %u\n", b, b + 1, to, to + 1);
		moved++;
	}
	for (unsigned b = 0; b < BLOCKS; b++) data += source[b] != NONE;
	snprintf(fits_line, sizeof fits_line, "the image fits: %u blocks to write%s", data, moved ? ", some moved around bad blocks" : "");
}

/* a block that is bad here without carrying a mark gets one, so that the restored system leaves it alone */
static void mark_bad(unsigned b)
{
	static uint8_t zero[BLOCK_RAW];
	if (marked(b)) return;
	write_block(b, zero);
	if (!marked(b)) printf("block %u could not be marked as bad\n", b);
}

/* every page within "limit" bits of what was meant */
static int close_to(unsigned b, const uint8_t *want, unsigned limit)
{
	static uint8_t got[THEA_RAW176];
	for (unsigned p = 0; p < PPB; p++) {
		int ok = 0;
		for (int r = 0; r < READS && !ok; r++) {
			unsigned d = 0;
			if (read_page(b, p, got)) continue;
			for (unsigned i = 0; i < THEA_RAW176; i++) d += __builtin_popcount(got[i] ^ want[p * THEA_RAW176 + i]);
			ok = d <= limit;
		}
		if (!ok) return 0;
	}
	return 1;
}

static double t_stick, t_write, t_verify;       /* where a restore spends its time */

static int restore_block(FILE *f, unsigned b)
{
	static uint8_t raw[BLOCK_RAW];
	if (source[b] == NONE) return 0;                  /* the wipe left it erased */
	double t0 = now();
	image_block(f, source[b], raw);
	t_stick += now() - t0;
	if (marked(b)) { printf("block %u is marked bad: not written\n", b); return -1; }
	/* blank pages of an erased block can show a stray bit: allow that much before writing again */
	for (int t = 0; t < TRIES; t++) {
		double t1 = now();
		int failed = write_block(b, raw);
		double t2 = now();
		t_write += t2 - t1;
		if (failed) continue;
		int exact = close_to(b, raw, 0), near = exact || close_to(b, raw, WEAK);
		t_verify += now() - t2;
		if (exact) return 0;
		if (near) { printf("block %u: written, with a weak bit the error correction covers\n", b); return 0; }
	}
	printf("block %u does not take the image's data\n", b);
	return -1;
}

static void restore(FILE *f)
{
	unsigned failed = 0;
	double start = now(), since = start;
	/* blocks 0..7 hold boot0 and go last, block 0 the very last: until then the machine falls back to FEL */
	for (unsigned b = 8; b < BLOCKS; b++) {
		if (bad[b]) mark_bad(b);
		else if (restore_block(f, b)) failed++;
		progress("restoring", b, &since);
	}
	if (failed) die("some blocks could not be written: boot0 was left out, so the machine still starts in FEL mode");
	for (unsigned b = 8; b--; )
		if (bad[b]) mark_bad(b);
		else if (restore_block(f, b)) failed++;
	if (failed) die("a boot0 block could not be written");
	printf("restored and verified\n");
	printf("time: %.0f s in all: %.0f reading the stick, %.0f writing, %.0f reading back\n", now() - start, t_stick, t_write, t_verify);
}

/* ---------------------------------------------------------------- backup */

struct tally { unsigned long clean, fixed, bits, blank, unchecked, unsteady; };

/* One page as it should be written back. A page that passes its error correction is saved as it is, or rebuilt clean if
 * bits had flipped. Anything else (boot0 and a few other areas use another format) is decided by repeated reads. */
static void backup_page(unsigned b, unsigned p, uint8_t *out, struct tally *t, FILE *list)
{
	static uint8_t got[VOTES][THEA_RAW176], plain[THEA_RAW176];
	int reads = 0;
	for (int r = 0; r < READS && reads < VOTES; r++) {
		if (read_page(b, p, got[reads])) continue;
		int n = thea_page_decode176(got[reads], p, plain);
		if (n == THEA_PAGE_ERASED) { memset(out, 0xff, THEA_RAW176); t->blank++; return; }
		if (n == 0) { memcpy(out, got[reads], THEA_RAW176); t->clean++; return; }
		if (n > 0) { thea_page_encode176(plain, plain + THEA_DATA_SIZE, p, out); t->fixed++; t->bits += n; return; }
		reads++;
	}
	if (reads < VOTES) { printf("block %u page %u cannot be read\n", b, p); die("the backup is not complete"); }
	int unsteady = 0;
	for (unsigned i = 0; i < THEA_RAW176; i++) {
		unsigned v = 0;
		for (int bit = 0; bit < 8; bit++) {
			int ones = 0;
			for (int r = 0; r < VOTES; r++) ones += got[r][i] >> bit & 1;
			if (ones && ones < VOTES) unsteady = 1;
			v |= (unsigned)(ones > VOTES / 2) << bit;
		}
		out[i] = v;
	}
	t->unchecked++;
	t->unsteady += unsteady;
	fprintf(list, "%u %u%s\n", b, p, unsteady ? " reads differ" : "");
}

static const char *stop_file;    /* when this file appears, a backup gives up: it has only been reading */

static void backup(const char *file)
{
	static uint8_t raw[BLOCK_RAW];
	static uint32_t sum[BLOCKS];
	char part[1024], notes[1024], details[1024];
	struct tally t = { 0 };
	unsigned skipped = 0;
	double start = now(), since = start, t_nand = 0, t_save = 0;
	if (!access(file, F_OK)) die("there is already a file of that name: a backup is never written over");
	snprintf(part, sizeof part, "%s.part", file);
	snprintf(notes, sizeof notes, "%s.unchecked", file);
	FILE *f = fopen(part, "wb"), *list = fopen(notes, "w");
	if (!f || !list) die("cannot create the backup");
	for (unsigned b = 0; b < BLOCKS; b++) {
		if (stop_file && !access(stop_file, F_OK)) {
			fclose(f);
			fclose(list);
			remove(part);
			remove(notes);
			printf("the backup was stopped\n");
			exit(3);
		}
		double t0 = now();
		if (bad[b]) { memset(raw, 0, sizeof raw); skipped++; }
		else for (unsigned p = 0; p < PPB; p++) backup_page(b, p, raw + p * THEA_RAW176, &t, list);
		double t1 = now();
		t_nand += t1 - t0;
		sum[b] = crc32_of(raw, sizeof raw);
		if (fwrite(raw, 1, sizeof raw, f) != sizeof raw) die("cannot write the backup: is there room?");
		t_save += now() - t1;
		progress("backing up", b, &since);
	}
	double t2 = now();
	if (fflush(f) || fsync(fileno(f)) || fclose(f) || fclose(list)) die("cannot write the backup");
	t_save += now() - t2;
	double check = now();

	/* read it back from the stick itself, not from memory */
	f = fopen(part, "rb");
	if (!f) die("cannot read the backup back");
	posix_fadvise(fileno(f), 0, 0, POSIX_FADV_DONTNEED);
	for (unsigned b = 0; b < BLOCKS; b++)
		if (fread(raw, 1, sizeof raw, f) != sizeof raw || crc32_of(raw, sizeof raw) != sum[b]) die("the backup did not save correctly");
	fclose(f);
	if (rename(part, file)) die("cannot name the backup");
	printf("time: %.0f s in all: %.0f reading the NAND, %.0f saving to the stick, %.0f checking the file\n", now() - start, t_nand, t_save, now() - check);
	/* the numbers are for whoever is diagnosing: on screen they would only worry an owner */
	snprintf(details, sizeof details, "%s.details", file);
	FILE *d = fopen(details, "w");
	if (d) {
		fprintf(d, "%lu pages good as read\n%lu pages repaired by error correction (%lu bits): normal for NAND\n%lu blank pages\n", t.clean, t.fixed, t.bits, t.blank);
		fprintf(d, "%lu pages in a format without error correction this tool reads, saved as %u reads agreed (%lu unsteady)\n", t.unchecked, VOTES, t.unsteady);
		fprintf(d, "%u bad blocks left out\n", skipped);
		fclose(d);
	}
	printf("Your backup is complete and checked.\n");
}

/* the marks on the chip, plus the table an earlier install left (blocks that failed in use carry no mark) */
static void scan(const char *out)
{
	static uint8_t raw[THEA_RAW176], plain[THEA_RAW176];
	unsigned marks = 0, stored = 0, total = 0;
	for (unsigned b = 0; b < BLOCKS; b++)
		if (marked(b)) { bad[b] = 1; marks++; }
	if (marks > THEA_MARK_MAX) die("too many blocks look bad: the chip is not being read correctly, nothing was written");
	static uint8_t newest[THEA_DATA_SIZE];
	uint32_t seq = 0;
	/* up to four copies are kept, older ones too: only the newest says what is bad now */
	for (unsigned b = BLOCKS - 4; b < BLOCKS; b++) {
		if (bad[b] || read_page(b, 0, raw) || thea_page_decode176(raw, 0, plain) < 0) continue;
		if (plain[THEA_DATA_SIZE + 1] != 0x42 || memcmp(plain, "THEABBT1", 8)) continue;
		uint32_t n = le32(plain + 12);
		/* the table's checksum is the kernel's crc32(~0, ...), without the final inversion */
		if (n > (THEA_DATA_SIZE - 20) / 2 || ~crc32_of(plain + 20, n * 2) != le32(plain + 16)) continue;
		if (le32(plain + 8) <= seq) continue;
		seq = le32(plain + 8);
		memcpy(newest, plain, sizeof newest);
	}
	for (uint32_t k = 0; seq && k < le32(newest + 12); k++) {
		unsigned x = newest[20 + 2 * k] | newest[21 + 2 * k] << 8;
		if (x < BLOCKS && !bad[x]) { bad[x] = 1; stored++; }
	}
	if (seq) printf("stored table number %u\n", seq);
	FILE *f = fopen(out, "w");
	if (!f) die("cannot write the list");
	for (unsigned b = 0; b < BLOCKS; b++)
		if (bad[b]) { fprintf(f, "%u\n", b); total++; }
	if (fclose(f)) die("cannot write the list");
	printf("%u blocks of the NAND are set aside as unusable. That is normal; they are left alone.\n", total);
	printf("(%u marked on the chip, %u more from an earlier install, %u more from your list)\n", marks, stored, total - marks - stored);
}

/* ---------------------------------------------------------------- the Linux file system, as a UBI image
 *
 * GitHub builds it ready made (ubinize). UBI finds its blocks by their headers, not by where they are. */
/* the image is whole, and there is room for it among "good" blocks; returns its length in blocks */
static unsigned image_pebs(FILE *f, unsigned good)
{
	char magic[4];
	if (fseek(f, 0, SEEK_END)) die("cannot read the Linux image");
	long long size = ftell(f);
	rewind(f);
	if (size < 3 * (long long)PEB || size % PEB || fread(magic, 1, 4, f) != 4 || memcmp(magic, "UBI#", 4))
		die("this is not a Linux image, or it is cut short");
	rewind(f);
	unsigned need = size / PEB;
	if (need + SPARE > good) die("the Linux image does not fit on this machine");
	return need;
}

/* ---------------------------------------------------------------- the one image
 *
 * Linux comes as one whole-chip image, the same kind of file as a backup, and is installed by the same restore. It is put
 * together here (by the build, on any PC) with everything at its usual place; restore moves things past bad blocks. */

/* a page image (boot0, U-Boot) that goes to a fixed place */
static size_t load_pages(const char *file, uint8_t *to, size_t room, const char *what)
{
	FILE *f = fopen(file, "rb");
	if (!f) die(what);
	size_t len = fread(to, 1, room + 1, f);
	fclose(f);
	if (!len || len > room || len % THEA_RAW176) die(what);
	return len;
}

static void image(const char *out, const char *boot0, const char *uboot, const char *start, const char *ubi, const char *files)
{
	static uint8_t b0[BLOCK_RAW + 1], ub[16 * BLOCK_RAW + 1], raw[BLOCK_RAW], data[PEB];
	size_t b0len = load_pages(boot0, b0, BLOCK_RAW, "boot0 is missing or not a page image");
	size_t ublen = load_pages(uboot, ub, 16 * BLOCK_RAW, "U-Boot is missing or not a page image");
	size_t total = load_stream(start);
	unsigned seqs = (total + PER_BLOCK - 1) / PER_BLOCK;
	FILE *u = fopen(ubi, "rb"), *f = fopen(out, "wb");
	if (!u || !f) die("cannot open the Linux file system or write the image");
	unsigned pebs = image_pebs(u, DATA_BLOCKS);
	for (unsigned b = 0; b < BLOCKS; b++) {
		memset(raw, 0xff, sizeof raw);
		if (b < 8 && !(b & 1)) memcpy(raw, b0, b0len);
		else if (b >= FIRST && b < FIRST + seqs) build_block(total, b - FIRST, raw);
		else if (b >= END && b < END + 32) {                      /* two copies of U-Boot */
			size_t at = (size_t)((b - END) % 16) * BLOCK_RAW;
			if (at < ublen) memcpy(raw, ub + at, ublen - at < BLOCK_RAW ? ublen - at : BLOCK_RAW);
		} else if (b >= DATA_FIRST && b < DATA_FIRST + pebs) {
			const uint8_t tag[8] = { 0xff, 0x55, 0, 0, 0x41, 0, 0, 0 };  /* as thea_mtd writes data */
			if (fread(data, 1, PEB, u) != PEB) die("cannot read the Linux file system");
			/* pages left blank at the end of a block stay erased: the file system writes them later */
			unsigned used = PPB;
			while (used) {
				unsigned i = 0;
				const uint8_t *pg = data + (used - 1) * THEA_DATA_SIZE;
				while (i < THEA_DATA_SIZE && pg[i] == 0xff) i++;
				if (i < THEA_DATA_SIZE) break;
				used--;
			}
			for (unsigned pg = 0; pg < used; pg++)
				thea_page_encode176(data + pg * THEA_DATA_SIZE, tag, pg, raw + pg * THEA_RAW176);
		}
		if (fwrite(raw, 1, sizeof raw, f) != sizeof raw) die("cannot write the image: is there room?");
	}
	if (files) {
		FILE *p = fopen(files, "rb");
		uint64_t n = 0;
		size_t got;
		if (!p) die("cannot open the files to carry");
		while ((got = fread(raw, 1, sizeof raw, p)) > 0) {
			if (fwrite(raw, 1, got, f) != got) die("cannot write the image: is there room?");
			n += got;
		}
		fclose(p);
		uint8_t t[16] = "THEAROOT";
		for (int i = 0; i < 8; i++) t[8 + i] = n >> (8 * i);
		if (!n || fwrite(t, 1, 16, f) != 16) die("cannot write the image: is there room?");
	}
	if (fclose(f)) die("cannot write the image");
	fclose(u);
	printf("%s: boot0, U-Boot, %u blocks of startup image, %u of Linux\n", out, seqs, pebs);
}

/* where the squashfs file systems packed inside a larger file begin: one "offset length" line for each */
static void squashfs_list(const char *file)
{
	int fd = open(file, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || st.st_size < 96) die("cannot read the file");
	size_t len = st.st_size;
	const unsigned char *d = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
	if (d == MAP_FAILED) die("cannot read the file");
	for (size_t i = 0; i + 96 <= len; i++) {
		if (d[i] != 'h' || memcmp(d + i, "hsqs", 4) || d[i + 28] != 4 || d[i + 29]) continue;    /* version 4 */
		unsigned long long used = 0;
		for (int k = 7; k >= 0; k--) used = used << 8 | d[i + 40 + k];
		if (used >= 96 && used <= len - i) printf("%zu %llu\n", i, used);
	}
}

/* The startup stream an image holds: the blocks from FIRST that are tagged as such, 1 KiB a page. */
static size_t image_stream(const char *file)
{
	static uint8_t raw[BLOCK_RAW], plain[THEA_RAW176];
	FILE *f = open_image(file);
	size_t total = 0;
	for (unsigned b = FIRST; b < END; b++) {
		image_block(f, b, raw);
		if (kind(raw) != DATA || thea_page_decode176(raw, 0, plain) < 0 || plain[THEA_DATA_SIZE + 1] != 0x54) break;
		for (unsigned p = 0; p < PPB; p++, total += CHUNK) {
			if (thea_page_decode176(raw + p * THEA_RAW176, p, plain) < 0) die("the image's startup files are damaged");
			memcpy(stream + total, plain, CHUNK);
		}
	}
	fclose(f);
	if (total <= CHUNK || le32(stream + 16) > total) die("the image has no startup files");
	return check_stream(le32(stream + 16));
}

/* ---------------------------------------------------------------- an update beside the system that is there */
static unsigned long long copied, shared;

static int same_contents(const char *a, const char *b)
{
	static char x[65536], y[65536];
	FILE *f = fopen(a, "rb"), *g = fopen(b, "rb");
	int same = f && g;
	size_t n;
	while (same && (n = fread(x, 1, sizeof x, f)) > 0) same = fread(y, 1, n, g) == n && !memcmp(x, y, n);
	if (f) fclose(f);
	if (g) fclose(g);
	return same;
}

static void copy_file(const char *from, const char *to)
{
	static char x[65536];
	FILE *f = fopen(from, "rb"), *g = fopen(to, "wb");
	size_t n;
	if (!f || !g) die("cannot copy a file: is there room?");
	while ((n = fread(x, 1, sizeof x, f)) > 0)
		if (fwrite(x, 1, n, g) != n) die("cannot copy a file: is there room?");
	if (ferror(f) || fclose(g)) die("cannot copy a file: is there room?");
	fclose(f);
}

/* "path" is below the top, "" for the top itself. Files under etc and var get their own copy, since they are changed where
 * they stand; all others are replaced whole when they change, and can be one file in both systems. */
static void merge(const char *from, const char *old, const char *to, const char *path)
{
	char a[4096], b[4096], c[4096];
	struct stat s, o;
	if (snprintf(a, sizeof a, "%s%s", from, path) >= (int)sizeof a || snprintf(b, sizeof b, "%s%s", old, path) >= (int)sizeof b ||
	    snprintf(c, sizeof c, "%s%s", to, path) >= (int)sizeof c) die("a file name is too long");
	if (lstat(a, &s)) die("cannot read the new system");
	if (S_ISDIR(s.st_mode)) {
		if (mkdir(c, 0700)) die("cannot make a folder: is there room?");
		DIR *d = opendir(a);
		struct dirent *e;
		if (!d) die("cannot read the new system");
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			char next[4096];
			if (snprintf(next, sizeof next, "%s/%s", path, e->d_name) >= (int)sizeof next) die("a file name is too long");
			merge(from, old, to, next);
		}
		closedir(d);
	} else if (S_ISREG(s.st_mode)) {
		int changes_in_place = !strncmp(path, "/etc/", 5) || !strncmp(path, "/var/", 5);
		if (!changes_in_place && !lstat(b, &o) && S_ISREG(o.st_mode) && o.st_size == s.st_size && o.st_mode == s.st_mode &&
		    o.st_uid == s.st_uid && o.st_gid == s.st_gid && same_contents(a, b) && !link(b, c)) { shared++; return; }
		copy_file(a, c);
		copied += s.st_size;
	} else if (S_ISLNK(s.st_mode)) {
		char target[4096];
		ssize_t n = readlink(a, target, sizeof target - 1);
		if (n < 0) die("cannot read a link");
		target[n] = 0;
		if (symlink(target, c)) die("cannot make a link");
	} else if (mknod(c, s.st_mode, s.st_rdev)) die("cannot make a special file");
	if (lchown(c, s.st_uid, s.st_gid)) die("cannot set an owner");
	if (!S_ISLNK(s.st_mode) && chmod(c, s.st_mode & 07777)) die("cannot set permissions");      /* after the owner */
}

int main(int argc, char **argv)
{
	int i = 1;
	for (; i + 1 < argc && !strncmp(argv[i], "--", 2); i += 2) {
		if (!strcmp(argv[i], "--bad")) bad_file = argv[i + 1];
		else if (!strcmp(argv[i], "--chip")) chip = argv[i + 1];
		else if (!strcmp(argv[i], "--stop")) stop_file = argv[i + 1];
		else die("unknown option");
	}
	int n = argc - i;
	const char *cmd = n > 0 ? argv[i] : "";
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (!strcmp(cmd, "squashfs") && n == 2) { squashfs_list(argv[i + 1]); return 0; }
	if (!strcmp(cmd, "image") && (n == 6 || n == 7)) {
		thea_nand_init();
		image(argv[i + 1], argv[i + 2], argv[i + 3], argv[i + 4], argv[i + 5], n == 7 ? argv[i + 6] : NULL);
		return 0;
	}
	if (!strcmp(cmd, "merge") && n == 4) {
		merge(argv[i + 1], argv[i + 2], argv[i + 3], "");
		printf("%llu files unchanged and shared, %llu MB of new ones\n", shared, copied / 1000000);
		return 0;
	}
	if (!strcmp(cmd, "payload") && n == 2) {
		FILE *f = open_image(argv[i + 1]);
		unsigned long long len = payload_length(f);
		if (!len) die("this image can only be installed, not used to update");
		printf("%llu %llu\n", (unsigned long long)CHIP_BYTES, len);
		return 0;
	}
	if (!strcmp(cmd, "scan") && n == 2) {
		if (bad_file) load_bad();
		thea_nand_init();
		open_chip();
		scan(argv[i + 1]);
		return 0;
	}
	if (!((!strcmp(cmd, "check") && n == 2) || (!strcmp(cmd, "wipe") && n == 1) ||
	      (!strcmp(cmd, "raw") && n == 3) || (!strcmp(cmd, "stream") && n == 2) ||
	      (!strcmp(cmd, "fits") && n == 2) || (!strcmp(cmd, "backup") && n == 2) || (!strcmp(cmd, "restore") && n == 2) ||
	      (!strcmp(cmd, "kernel") && n == 2) || (!strcmp(cmd, "check-kernel") && n == 2)))
		die("usage: thea-install [--bad <file>] [--chip <file>] scan|check|wipe|raw|stream|backup|fits|restore|image ...");
	load_bad();
	thea_nand_init();
	if (!strcmp(cmd, "check")) { load_stream(argv[i + 1]); return 0; }
	if (!strcmp(cmd, "check-kernel")) { image_stream(argv[i + 1]); return 0; }
	if (!strcmp(cmd, "kernel")) { size_t total = image_stream(argv[i + 1]); open_chip(); write_stream(total); return 0; }
	if (!strcmp(cmd, "stream")) { size_t total = load_stream(argv[i + 1]); open_chip(); write_stream(total); return 0; }
	if (!strcmp(cmd, "fits")) { FILE *f = open_image(argv[i + 1]); fit(f); puts(fits_line); return 0; }
	open_chip();
	if (!strcmp(cmd, "wipe")) wipe();
	else if (!strcmp(cmd, "backup")) backup(argv[i + 1]);
	else if (!strcmp(cmd, "restore")) { FILE *f = open_image(argv[i + 1]); fit(f); restore(f); }
	else write_raw(strtoul(argv[i + 1], NULL, 10), argv[i + 2]);
	return 0;
}
