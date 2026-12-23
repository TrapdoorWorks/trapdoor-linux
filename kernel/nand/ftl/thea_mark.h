/* SPDX-License-Identifier: Dual MIT/GPL */
/*
 * Is this block marked bad? Looks at one raw page (2048 data + 128 spare bytes) as it comes off the chip. A block is
 * marked when any of its pages 0, 1 and 63 is. Shared by the driver and the installer.
 *
 * Erasing a block destroys its mark for good, so this is asked before every erase. Machines arrive with the stock system
 * on them, where most good blocks have data in the places a factory mark would be, so the usual "spare byte is not FF"
 * rule cannot be used alone. Seen on two units: a factory-bad block reads as zeros from end to end.
 */
#ifndef THEA_MARK_H
#define THEA_MARK_H

#define THEA_MARK_PAGES   { 0, 1, 63 }
#define THEA_MARK_MAX     80            /* the chip is allowed this many bad blocks; more means the reading is wrong */

static inline int thea_mark_bits(unsigned char c)      /* zero bits in a byte */
{
	int n = 0;
	for (c = ~c; c; c &= c - 1) n++;
	return n;
}

static inline int thea_page_marked(const unsigned char *raw)
{
	unsigned zero = 0, other = 0;

	for (unsigned i = 0; i < 2048 + 128; i++) {
		zero += !raw[i];
		other += raw[i] != 0xff;
	}
	/* a page of zeros (a few stray bits allowed): data as written by stock or by us is scrambled and never looks so */
	if (zero >= (2048 + 128) * 15 / 16) return 1;
	/* zeros at both places the maker marks, two bytes each */
	if (!raw[0] && !raw[1] && !raw[2048] && !raw[2049]) return 1;
	/* a blank page with a mark: a chip that nothing was ever written to */
	return other <= 16 && (thea_mark_bits(raw[0]) >= 4 || thea_mark_bits(raw[2048]) >= 4);
}
#endif
