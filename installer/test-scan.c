// SPDX-License-Identifier: Dual MIT/GPL
/* The stock layout's scan (kernel/nand/ftl) on a small chip in memory, with damage in the places that decide which copy
 * of a unit is served. The rule: the right data, or an error or a count that makes the driver refuse. Never old data.
 *   test-scan            exits 1 and says what went wrong */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "thea_nand.h"

#define USED 1604u                               /* blocks held in memory; the rest of the chip is blank */
static uint8_t chip[USED * THEA_PAGES_PER_BLOCK][THEA_RAW176];
static uint8_t slow_ok[USED * THEA_PAGES_PER_BLOCK];    /* damaged for a normal read, good for a slow one */
static int failed;
#define CHECK(c, ...) do { if (!(c)) { printf("scan: " __VA_ARGS__); putchar('\n'); failed = 1; } } while (0)

static int rd_slow(void *ctx, uint32_t pg, uint8_t *raw)
{
	(void)ctx;
	if (pg / THEA_PAGES_PER_BLOCK >= USED) memset(raw, 0xff, THEA_RAW176);
	else memcpy(raw, chip[pg], THEA_RAW176);
	return 0;
}

static int rd(void *ctx, uint32_t pg, uint8_t *raw)
{
	rd_slow(ctx, pg, raw);
	if (pg / THEA_PAGES_PER_BLOCK < USED && slow_ok[pg]) for (unsigned i = 0; i < 1024; i += 8) raw[i] ^= 0x55;
	return 0;
}

/* a pair as stock writes it: units first.. filled with <fill>, sequence seq, the footer with its tags */
static void pair(unsigned b, unsigned first, unsigned seq, uint8_t fill)
{
	uint8_t data[THEA_DATA_SIZE];
	for (unsigned p = 0; p < 64; p++) {
		unsigned u = first + p;
		uint8_t even[8] = { 0xff, 0xc0, u >> 16, u >> 8, u, 0, 0, 0 }, odd[8] = { 0xff, 0xff, seq >> 8, seq, 0, 0, 0, 0 };
		memset(data, fill, sizeof data);
		if (p == 63) {
			memset(data, 0xff, sizeof data);
			for (unsigned k = 0; k < 63; k++) { data[4 * k] = first + k; data[4 * k + 1] = (first + k) >> 8; data[4 * k + 2] = data[4 * k + 3] = 0; }
		}
		thea_page_encode176(data, even, p, chip[b * 64 + p]);
		thea_page_encode176(data, odd, p, chip[(b + 1) * 64 + p]);
	}
}

static void wreck(unsigned b, unsigned p) { for (unsigned i = 0; i < 1024; i += 8) chip[b * 64 + p][i] ^= 0x55; }

/* units 100.. exist twice: old (0x11) in pair 100, new (0x22) in pair 200 */
static void fresh(void)
{
	memset(chip, 0xff, sizeof chip);
	memset(slow_ok, 0, sizeof slow_ok);
	pair(100, 100, 5, 0x11);
	pair(200, 100, 6, 0x22);
}

static void expect(const char *what, thea_read_raw_fn slow, unsigned skipped, unsigned rescued, unsigned unreadable, int unit0, int others)
{
	struct thea_ftl f;
	uint8_t buf[THEA_UNIT_SIZE];
	int rc = thea_ftl_open(&f, rd, slow, NULL, THEA_SCAN_FOOTER);
	CHECK(!rc, "%s: open says %d", what, rc);
	if (rc) return;
	CHECK(f.st.pairs_skipped_bad == skipped && f.st.pairs_rescued == rescued && f.st.pairs_unreadable == unreadable,
	      "%s: %u skipped, %u rescued, %u unreadable", what, f.st.pairs_skipped_bad, f.st.pairs_rescued, f.st.pairs_unreadable);
	if (!unreadable) {                       /* otherwise the driver refuses the chip */
		int got = thea_ftl_read_unit(&f, 100, buf) ? -1 : buf[0];
		CHECK(got == unit0, "%s: the unit on page 0 reads %d", what, got);
		got = thea_ftl_read_unit(&f, 101, buf) ? -1 : buf[4095];
		CHECK(got == others, "%s: the unit on page 1 reads %d", what, got);
	}
	thea_ftl_close(&f);
}

int main(void)
{
	thea_nand_init();
	fresh(); expect("no damage", NULL, 0, 0, 0, 0x22, 0x22);
	fresh(); wreck(200, 0); expect("page 0 of the even block", NULL, 0, 1, 0, -1, 0x22);
	fresh(); wreck(201, 0); expect("page 0 of the odd block", NULL, 0, 1, 0, -1, 0x22);
	fresh(); slow_ok[200 * 64] = slow_ok[201 * 64] = 1; expect("page 0 good when read slowly", rd_slow, 0, 0, 0, 0x22, 0x22);
	fresh(); for (unsigned p = 0; p < 64; p++) wreck(200, p);
	expect("the whole even block", NULL, 0, 0, 1, 0, 0);
	fresh(); for (unsigned p = 0; p < 64; p++) wreck(201, p);
	expect("the whole odd block", NULL, 0, 0, 1, 0, 0);
	fresh(); memset(chip[1600 * 64], 0, 2 * 64 * THEA_RAW176); for (unsigned p = 0; p < 64; p++) memset(chip[p], 0x5a, THEA_RAW176);
	expect("a marked pair and boot0", NULL, 2, 0, 0, 0x22, 0x22);
	if (!failed) puts("scan: every kind of damage gives the right data or is noticed");
	return failed;
}
