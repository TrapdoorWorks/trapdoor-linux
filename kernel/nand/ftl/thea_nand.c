/* thea_nand: page decode (descramble + BCH t=32) and the flash translation layer's logical map.
 * See thea_nand.h. Port of tools/ecc_bch.py, tools/spare3.py, tools/ftl4.py (rule A) and the footer notes in
 * ../README.md. No OS dependencies except <stdlib.h>/<string.h>, so it can move into a kernel module later. */
#include "thea_compat.h"
#include "thea_nand.h"
#include "thea_mark.h"
#include "thea_nand_consts.h"

#define THEA_ERASED_MAX_ZEROS 16     /* a page with at most this many 0 bits counts as erased */
#define EIO_   5
#define ENOMEM_ 12

/* ---------------------------------------------------------------- scrambler */

static uint8_t KS_DATA[64][THEA_DATA_SIZE];
static uint8_t KS_SPARE[64][THEA_SPARE_SIZE];

static void scrambler_init(void)
{
	static uint8_t bits[8192 + 512];
	for (unsigned idx = 0; idx < 64; idx++) {
		for (int i = 0; i < 15; i++) bits[i] = (SCRAMBLE_SEED[idx] >> i) & 1;
		for (int n = 15; n < 8192 + 512; n++) bits[n] = bits[n - 14] ^ bits[n - 15];
		for (int j = 0; j < 1024; j++) {                      /* both 1 KB sectors restart from the same seed */
			uint8_t b = 0;
			for (int k = 0; k < 8; k++) b |= bits[j * 8 + k] << k;
			KS_DATA[idx][j] = KS_DATA[idx][1024 + j] = b;
		}
		for (int j = 0; j < 64; j++) {                        /* the spare area continues the recurrence */
			uint8_t b = 0;
			for (int k = 0; k < 8; k++) b |= bits[8192 + j * 8 + k] << k;
			KS_SPARE[idx][j] = b;
		}
	}
}

/* ---------------------------------------------------------------- GF(2^14) and BCH */

#define GF_N 16383
#define FPOLY 0x5803
#define BCH_NBITS 448                       /* parity bits */
#define MSG_BITS 8256                       /* 1024 data bytes + 8 tag bytes */

static uint16_t EXP[2 * GF_N + 2], LOG[GF_N + 1];
static uint64_t HI[256][7], BT[256][7];     /* byte-at-a-time remainder tables (448-bit registers, word 0 = top) */
static uint8_t REV[256];

static void mulx(uint64_t r[7])             /* r = r * x mod g */
{
	uint64_t carry = r[0] >> 63;
	for (int i = 0; i < 6; i++) r[i] = (r[i] << 1) | (r[i + 1] >> 63);
	r[6] <<= 1;
	if (carry) for (int i = 0; i < 7; i++) r[i] ^= BCH_G0[i];
}

static void bch_init(void)
{
	unsigned v = 1;
	for (int i = 0; i < GF_N; i++) {
		EXP[i] = v; LOG[v] = i;
		v <<= 1;
		if (v >> 14) v ^= FPOLY;
	}
	for (int i = GF_N; i < 2 * GF_N + 2; i++) EXP[i] = EXP[i - GF_N];

	for (int i = 0; i < 256; i++) {
		uint8_t b = 0;
		for (int k = 0; k < 8; k++) if (i & (1 << k)) b |= 1 << (7 - k);
		REV[i] = b;
	}
	uint64_t pw[8][7];                         /* x^(448+i) mod g, i = 0..7 */
	memcpy(pw[0], BCH_G0, sizeof pw[0]);
	for (int i = 1; i < 8; i++) { memcpy(pw[i], pw[i - 1], sizeof pw[i]); mulx(pw[i]); }
	for (int t = 0; t < 256; t++) {
		memset(HI[t], 0, sizeof HI[t]); memset(BT[t], 0, sizeof BT[t]);
		for (int i = 0; i < 8; i++) if (t & (1 << i)) {
			for (int w = 0; w < 7; w++) { HI[t][w] ^= pw[i][w]; BT[t][w] ^= pw[7 - i][w]; }
		}
	}
}

static void bch_feed(uint64_t r[7], const uint8_t *p, size_t n)
{
	while (n--) {
		unsigned t = (unsigned)(r[0] >> 56);
		const uint64_t *h = HI[t], *b = BT[*p++];
		r[0] = (r[0] << 8) | (r[1] >> 56); r[1] = (r[1] << 8) | (r[2] >> 56);
		r[2] = (r[2] << 8) | (r[3] >> 56); r[3] = (r[3] << 8) | (r[4] >> 56);
		r[4] = (r[4] << 8) | (r[5] >> 56); r[5] = (r[5] << 8) | (r[6] >> 56);
		r[6] <<= 8;
		for (int i = 0; i < 7; i++) r[i] ^= h[i] ^ b[i];
	}
}

/* The stored parity (56 bytes, each bit-reversed, big-endian) as a 448-bit register. */
static void parity_to_reg(const uint8_t *p56, uint64_t r[7])
{
	for (int i = 0; i < 7; i++) {
		uint64_t w = 0;
		for (int k = 0; k < 8; k++) w = (w << 8) | REV[p56[i * 8 + k]];
		r[i] = w;
	}
}

static int bit_of(const uint64_t r[7], int k) { return (r[6 - k / 64] >> (k % 64)) & 1; }

/* Binary Berlekamp-Massey. S[1..64]. Returns locator degree, locator in C[0..L]. */
static int bm(const uint16_t S[65], uint16_t C[], int *lenC_out)
{
	uint16_t B[160], T[160];
	int lenC = 1, lenB = 1, L = 0, m = 1;
	unsigned b = 1;
	C[0] = 1; B[0] = 1;
	for (int n = 0; n < 64; n++) {
		unsigned d = S[n + 1];
		for (int i = 1; i <= L; i++)
			if (i < lenC && C[i] && S[n + 1 - i]) d ^= EXP[LOG[C[i]] + LOG[S[n + 1 - i]]];
		if (!d) { m++; continue; }
		int lenT = lenC;
		memcpy(T, C, lenC * sizeof C[0]);
		unsigned coef = EXP[(LOG[d] - LOG[b] + GF_N) % GF_N];
		int need = lenB + m;
		if (lenC < need) { memset(C + lenC, 0, (need - lenC) * sizeof C[0]); lenC = need; }
		for (int i = 0; i < lenB; i++)
			if (B[i]) C[i + m] ^= EXP[LOG[coef] + LOG[B[i]]];
		if (2 * L <= n) {
			L = n + 1 - L;
			memcpy(B, T, lenT * sizeof T[0]); lenB = lenT;
			b = d; m = 1;
		} else {
			m++;
		}
	}
	if (lenC > L + 1) lenC = L + 1;
	*lenC_out = lenC;
	return L;
}

/* Corrects plain[] in place from the remainder r. Returns the bit count, or -1 if uncorrectable. */
static int bch_correct(const uint64_t r[7], uint8_t *plain, int half)
{
	const int msg_bits = half ? 8192 : MSG_BITS;
	uint16_t S[65] = {0}, C[160];
	uint16_t ks[BCH_NBITS]; int nk = 0;
	for (int k = 0; k < BCH_NBITS; k++) if (bit_of(r, k)) ks[nk++] = k;
	for (int i = 1; i <= 64; i++) {
		unsigned s = 0;
		for (int j = 0; j < nk; j++) s ^= EXP[(i * ks[j]) % GF_N];
		S[i] = s;
	}
	int lenC, L = bm(S, C, &lenC);
	if (L > 32) return -1;

	int roots[40], nr = 0;
	for (int e = 0; e < BCH_NBITS + msg_bits; e++) {
		unsigned s = C[0];
		for (int i = 1; i < lenC; i++)
			if (C[i]) s ^= EXP[(LOG[C[i]] + GF_N - (int)(((long)i * e) % GF_N)) % GF_N];
		if (!s) {
			if (nr >= 40) return -1;
			roots[nr++] = e;
		}
	}
	if (nr != L) return -1;
	for (int i = 0; i < nr; i++) {
		int e = roots[i];
		if (e < BCH_NBITS) {
			plain[(half ? 2112 : THEA_DATA_SIZE + 8) + (55 - e / 8)] ^= 1 << (7 - e % 8);
		} else if (half) {
			int j = 8192 - 1 - (e - BCH_NBITS);
			plain[1024 + j / 8] ^= 1 << (j % 8);
		} else {
			int j = MSG_BITS - 1 - (e - BCH_NBITS);
			if (j < 8192) plain[j / 8] ^= 1 << (j % 8);
			else plain[THEA_DATA_SIZE + (j - 8192) / 8] ^= 1 << ((j - 8192) % 8);
		}
	}
	return nr;
}

void thea_nand_init(void)
{
	scrambler_init();
	bch_init();
}

int thea_page_decode(const uint8_t raw[THEA_RAW_SIZE], unsigned page_idx, uint8_t plain[THEA_RAW_SIZE])
{
	size_t i, zeros = 0;
	for (i = 0; i < THEA_RAW_SIZE && zeros <= THEA_ERASED_MAX_ZEROS; i++)       /* erased pages show a few stray 0 bits; scrambled data never does */
		zeros += 8 - THEA_POP8(raw[i]);
	if (zeros <= THEA_ERASED_MAX_ZEROS) { memcpy(plain, raw, THEA_RAW_SIZE); return THEA_PAGE_ERASED; }

	const uint8_t *kd = KS_DATA[page_idx & 63], *ks = KS_SPARE[page_idx & 63];
	for (i = 0; i < THEA_DATA_SIZE; i++) plain[i] = raw[i] ^ kd[i];
	for (i = 0; i < THEA_SPARE_SIZE; i++) plain[THEA_DATA_SIZE + i] = raw[THEA_DATA_SIZE + i] ^ ks[i];

	uint64_t r[7] = {0}, par[7];
	bch_feed(r, plain, 1024);
	bch_feed(r, plain + THEA_DATA_SIZE, 8);
	parity_to_reg(plain + THEA_DATA_SIZE + 8, par);
	uint64_t any = 0;
	for (int w = 0; w < 7; w++) { r[w] ^= par[w]; any |= r[w]; }
	if (!any) return 0;
	int n = bch_correct(r, plain, 0);
	return n < 0 ? THEA_PAGE_BAD_ECC : n;
}

/* The full 2176-byte page: the second 1 KB half has its own codeword. Its message is data bytes 1024..2047 only (no tag),
 * its 56 parity bytes are at 2112..2167 (scrambled with the first 56 bytes of the spare keystream), bytes 2168..2175 stay 0xFF.
 * Returns the bit errors corrected in both halves, THEA_PAGE_ERASED, or THEA_PAGE_BAD_ECC (either half uncorrectable). */
int thea_page_decode176(const uint8_t raw[THEA_RAW176], unsigned page_idx, uint8_t plain[THEA_RAW176])
{
	size_t i, zeros = 0;
	int n1 = thea_page_decode(raw, page_idx, plain);
	for (i = THEA_RAW_SIZE; i < THEA_RAW176 && zeros <= THEA_ERASED_MAX_ZEROS; i++) zeros += 8 - THEA_POP8(raw[i]);
	if (n1 == THEA_PAGE_ERASED) {
		if (zeros > THEA_ERASED_MAX_ZEROS) return THEA_PAGE_BAD_ECC;
		memcpy(plain + THEA_RAW_SIZE, raw + THEA_RAW_SIZE, THEA_RAW176 - THEA_RAW_SIZE);
		return THEA_PAGE_ERASED;
	}
	if (n1 < 0) return THEA_PAGE_BAD_ECC;
	const uint8_t *ks = KS_SPARE[page_idx & 63];
	for (i = 0; i < 56; i++) plain[THEA_RAW_SIZE + i] = raw[THEA_RAW_SIZE + i] ^ ks[i];
	for (; i < THEA_RAW176 - THEA_RAW_SIZE; i++) plain[THEA_RAW_SIZE + i] = raw[THEA_RAW_SIZE + i];

	uint64_t r[7] = {0}, par[7];
	bch_feed(r, plain + 1024, 1024);
	parity_to_reg(plain + THEA_RAW_SIZE, par);
	uint64_t any = 0;
	for (int w = 0; w < 7; w++) { r[w] ^= par[w]; any |= r[w]; }
	if (!any) return n1;
	int n2 = bch_correct(r, plain, 1);
	return n2 < 0 ? THEA_PAGE_BAD_ECC : n1 + n2;
}

/* ---------------------------------------------------------------- page encoder */

/* The inverse of parity_to_reg. */
static void reg_to_parity(const uint64_t r[7], uint8_t *p56)
{
	for (int i = 0; i < 7; i++)
		for (int k = 0; k < 8; k++) p56[i * 8 + k] = REV[(r[i] >> (56 - 8 * k)) & 0xff];
}

/* Build the 2176 raw bytes to program: data and tag, both BCH codewords, scrambled for this page of its block.
 * Same output as Codec.encode176 in ../tools/build_restore_image.py. raw must not overlap data or tag. */
void thea_page_encode176(const uint8_t data[THEA_DATA_SIZE], const uint8_t tag[8], unsigned page_idx, uint8_t raw[THEA_RAW176])
{
	const uint8_t *kd = KS_DATA[page_idx & 63], *ks = KS_SPARE[page_idx & 63];
	uint8_t par[56];
	uint64_t r[7] = {0};
	size_t i;

	bch_feed(r, data, 1024);
	bch_feed(r, tag, 8);
	reg_to_parity(r, par);
	for (i = 0; i < THEA_DATA_SIZE; i++) raw[i] = data[i] ^ kd[i];
	for (i = 0; i < 8; i++) raw[THEA_DATA_SIZE + i] = tag[i] ^ ks[i];
	for (i = 0; i < 56; i++) raw[THEA_DATA_SIZE + 8 + i] = par[i] ^ ks[8 + i];

	memset(r, 0, sizeof r);
	bch_feed(r, data + 1024, 1024);
	reg_to_parity(r, par);
	for (i = 0; i < 56; i++) raw[THEA_RAW_SIZE + i] = par[i] ^ ks[i];
	memset(raw + THEA_RAW_SIZE + 56, 0xff, THEA_RAW176 - THEA_RAW_SIZE - 56);
}

/* ---------------------------------------------------------------- flash translation layer */

#define NO_LOC 0xFFFFFFFFu
#define TAG_DATA 0xc0                       /* spare tag byte 1 of a data page in an even block */

/* full=0: decode only the first codeword (data bytes 0..1023 + the page tag), enough to read a page's tag while
 * scanning. full=1: decode both codewords of the whole 2176-byte page, so data bytes 1024..2047 are ECC-corrected
 * too; used to serve file data, where an uncorrected flip in the second half would otherwise go out silently. */
static int read_decode(struct thea_ftl *f, uint32_t blk, unsigned pg, uint8_t plain[THEA_RAW176], int full)
{
	uint32_t phys = blk * THEA_PAGES_PER_BLOCK + pg;
	if (f->read_raw(f->ctx, phys, f->raw)) return -EIO_;
	f->st.pages_read++;
	int n = full ? thea_page_decode176(f->raw, pg, plain) : thea_page_decode(f->raw, pg, plain);
	/* Read-retry: a page that will not decode may be a marginal cell read non-deterministically. When the context
	 * offers a slower reader, read it again more slowly and decode once more before giving up (the stock firmware
	 * does the same, plus a per-vendor Vref shift). Keeps the normal path free of any extra decode. */
	if (n == THEA_PAGE_BAD_ECC && f->read_raw_slow && !f->read_raw_slow(f->ctx, phys, f->raw)) {
		int n2 = full ? thea_page_decode176(f->raw, pg, plain) : thea_page_decode(f->raw, pg, plain);
		if (n2 != THEA_PAGE_BAD_ECC) { n = n2; f->st.pages_retried++; }
	}
	if (n > 0) f->st.bits_corrected += n;
	if (n == THEA_PAGE_BAD_ECC) f->st.pages_bad_ecc++;
	return n;
}

static uint32_t tag24(const uint8_t *spare) { return ((uint32_t)spare[2] << 16) | (spare[3] << 8) | spare[4]; }

static void skip_pair(struct thea_ftl *f, uint32_t b)
{
	if (f->st.pairs_skipped_bad < THEA_MAX_SKIPPED) f->skipped[f->st.pairs_skipped_bad] = b;
	f->st.pairs_skipped_bad++;
}

/* blocks below this hold boot0 and the boot package at fixed places: never pairs of the translation layer */
#define FIXED_BLOCKS 60u

/* is either block of the pair marked bad? 1, 0 or -EIO_ */
static int pair_marked(struct thea_ftl *f, uint32_t b)
{
	static const uint8_t pages[] = THEA_MARK_PAGES;
	for (unsigned h = 0; h < 2; h++)
		for (unsigned i = 0; i < sizeof pages / sizeof *pages; i++) {
			if (f->read_raw(f->ctx, (b + h) * THEA_PAGES_PER_BLOCK + pages[i], f->raw)) return -EIO_;
			if (thea_page_marked(f->raw)) return 1;
		}
	return 0;
}

/* Page 0 of a block would not decode. Every page of a data block carries the same kind byte (even block) and sequence
 * number (odd block), so the first page that does decode tells the same. THEA_PAGE_BAD_ECC if there is none. */
static int rescue_tag(struct thea_ftl *f, uint32_t blk, uint8_t *plain)
{
	for (unsigned p = 1; p < 63; p++) {
		int n = read_decode(f, blk, p, plain, 0);
		if (n >= 0 || n == -EIO_) return n;
	}
	return THEA_PAGE_BAD_ECC;
}

/* Rule A: the copy with the greatest (sequence, block, page) wins. */
static void offer(struct thea_ftl *f, uint32_t tag, uint16_t seq, uint32_t blk, unsigned pg)
{
	if (tag >= THEA_MAX_UNITS) return;
	uint32_t loc = (blk << 6) | pg;
	if (f->loc[tag] != NO_LOC) {
		f->st.units_multi += (f->seq[tag] != 0xFFFF);         /* counted once per extra copy below */
		uint32_t cur = f->loc[tag];
		if (f->seq[tag] > seq || (f->seq[tag] == seq && cur > loc)) return;
	}
	f->loc[tag] = loc;
	f->seq[tag] = seq;
}

static void unreadable_pair(struct thea_ftl *f, uint32_t b)
{
	if (!f->st.pairs_unreadable++) f->unreadable = b;
}

static uint32_t crc32_zlib(const uint8_t *p, size_t n)
{
	uint32_t c = 0xFFFFFFFFu;
	while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1)); }
	return ~c;
}

/* The sunxi MBR: four copies of 16 KiB at logical offsets 0, 16, 32 and 48 KiB.
 *   u32 crc (zlib CRC32 of the following 16380 bytes) | u32 version | "softw411" | u32 copies | u32 index | u32 count
 *   then at +32, `count` entries of 128 bytes: u32 addr_hi, addr_lo, len_hi, len_lo (sectors of 512 bytes), class[16], name[16], ... */
#define MBR_SIZE 16384u
static void read_mbr(struct thea_ftl *f)
{
	uint8_t *m = THEA_ALLOC(MBR_SIZE);
	f->nparts = 0; f->units = 0;
	if (!m) return;
	for (unsigned copy = 0; copy < 4; copy++) {
		int ok = 1;
		for (unsigned i = 0; i < MBR_SIZE / THEA_UNIT_SIZE && ok; i++) {
			uint32_t u = copy * (MBR_SIZE / THEA_UNIT_SIZE) + i;
			if (f->loc[u] == NO_LOC || thea_ftl_read_unit(f, u, m + i * THEA_UNIT_SIZE)) ok = 0;
		}
		if (!ok || memcmp(m + 8, "softw411", 8)) continue;
		uint32_t stored = m[0] | (m[1] << 8) | (m[2] << 16) | ((uint32_t)m[3] << 24);
		uint32_t count = m[24] | (m[25] << 8) | (m[26] << 16) | ((uint32_t)m[27] << 24);
		if (stored != crc32_zlib(m + 4, MBR_SIZE - 4) || count == 0 || count > (MBR_SIZE - 32) / 128) continue;

		uint64_t end = 0; unsigned np = 0;
		for (uint32_t i = 0; i < count && np < THEA_MAX_PARTS; i++) {
			const uint8_t *e = m + 32 + 128 * i;
			uint64_t start = ((uint64_t)(e[0] | (e[1] << 8) | (e[2] << 16) | ((uint32_t)e[3] << 24)) << 32) |
					 (e[4] | (e[5] << 8) | (e[6] << 16) | ((uint32_t)e[7] << 24));
			uint64_t len   = ((uint64_t)(e[8] | (e[9] << 8) | (e[10] << 16) | ((uint32_t)e[11] << 24)) << 32) |
					 (e[12] | (e[13] << 8) | (e[14] << 16) | ((uint32_t)e[15] << 24));
			struct thea_part *p = &f->part[np++];
			memcpy(p->name, e + 32, 16); p->name[16] = 0;
			p->offset = start * 512; p->size = len * 512;
			if (len && p->offset + p->size > end) end = p->offset + p->size;
		}
		if (end > (uint64_t)THEA_MAX_UNITS * THEA_UNIT_SIZE) continue;       /* implausible: try the next copy */
		f->nparts = np;
		f->units = (uint32_t)((end + THEA_UNIT_SIZE - 1) / THEA_UNIT_SIZE);
		break;
	}
	THEA_FREE(m);
}

const struct thea_part *thea_ftl_find_part(const struct thea_ftl *f, const char *name)
{
	for (unsigned i = 0; i < f->nparts; i++)
		if (f->part[i].size && !strcmp(f->part[i].name, name)) return &f->part[i];
	return NULL;
}

int thea_ftl_open(struct thea_ftl *f, thea_read_raw_fn rd, thea_read_raw_fn rd_slow, void *ctx, enum thea_scan_mode mode)
{
	uint8_t *pl, *pl2;
	memset(f, 0, sizeof *f);
	f->read_raw = rd; f->read_raw_slow = rd_slow; f->ctx = ctx; f->strict = 1;
	f->loc = THEA_ALLOC(THEA_MAX_UNITS * sizeof *f->loc);
	f->seq = THEA_ALLOC(THEA_MAX_UNITS * sizeof *f->seq);
	f->scratch = THEA_ALLOC(3 * THEA_RAW176 + THEA_UNIT_SIZE);
	if (!f->loc || !f->seq || !f->scratch) { thea_ftl_close(f); return -ENOMEM_; }
	f->raw = f->scratch; f->pl = f->raw + THEA_RAW176; f->pl2 = f->pl + THEA_RAW176; f->unitbuf = f->pl2 + THEA_RAW176;
	pl = f->pl; pl2 = f->pl2;
	memset(f->loc, 0xff, THEA_MAX_UNITS * sizeof *f->loc);
	memset(f->seq, 0, THEA_MAX_UNITS * sizeof *f->seq);

	for (uint32_t b = 0; b < THEA_BLOCKS; b += 2) {
		int n = read_decode(f, b, 0, pl, 0), rescued = 0;
		if (n == THEA_PAGE_BAD_ECC) {
			int m = b < FIXED_BLOCKS ? 1 : pair_marked(f, b);
			if (m < 0) { thea_ftl_close(f); return -EIO_; }
			if (m) { skip_pair(f, b); continue; }                      /* as expected */
			n = rescue_tag(f, b, pl);
			rescued = 1;
			if (n == THEA_PAGE_BAD_ECC) { unreadable_pair(f, b); continue; }
		}
		if (n == -EIO_) { thea_ftl_close(f); return -EIO_; }
		if (n < 0 || pl[THEA_DATA_SIZE + 1] != TAG_DATA) continue;      /* not a data block (erased, free) */
		n = read_decode(f, b + 1, 0, pl2, 0);
		if (n == THEA_PAGE_BAD_ECC) {
			int m = pair_marked(f, b);
			if (m < 0) { thea_ftl_close(f); return -EIO_; }
			if (m) { skip_pair(f, b); continue; }
			n = rescue_tag(f, b + 1, pl2);
			rescued = 1;
			if (n == THEA_PAGE_BAD_ECC) { unreadable_pair(f, b); continue; }
		}
		if (n == -EIO_) { thea_ftl_close(f); return -EIO_; }
		if (n < 0) continue;                                            /* erased */
		f->st.pairs_rescued += rescued;
		uint16_t seq = (pl2[THEA_DATA_SIZE + 2] << 8) | pl2[THEA_DATA_SIZE + 3];
		f->st.pairs_used++;

		int done = 0;
		if (mode == THEA_SCAN_FOOTER) {
			n = read_decode(f, b, 63, pl2, 0);
			if (n == -EIO_) { thea_ftl_close(f); return -EIO_; }
			if (n >= 0) {                                              /* footer: 63 little-endian u32 tags */
				uint32_t tags[63]; int ok = 1;
				for (int p = 0; p < 63; p++) {
					const uint8_t *q = pl2 + 4 * p;
					tags[p] = q[0] | (q[1] << 8) | (q[2] << 16) | ((uint32_t)q[3] << 24);
					if (tags[p] != 0xFFFFFFFFu && tags[p] >= THEA_MAX_UNITS) ok = 0;
				}
				if (ok) {
					for (int p = 0; p < 63; p++) if (tags[p] != 0xFFFFFFFFu) offer(f, tags[p], seq, b, p);
					done = 1;
				}
			}
			if (!done) f->st.footer_fallbacks++;
		}
		if (!done) {
			for (unsigned p = 0; p < 63; p++) {
				n = read_decode(f, b, p, pl2, 0);
				if (n == -EIO_) { thea_ftl_close(f); return -EIO_; }
				if (n == THEA_PAGE_BAD_ECC) f->st.scan_lost_pages++;
				if (n < 0 || pl2[THEA_DATA_SIZE + 1] != TAG_DATA) continue;
				offer(f, tag24(pl2 + THEA_DATA_SIZE), seq, b, p);
			}
		}
	}
	for (uint32_t u = 0; u < THEA_MAX_UNITS; u++) f->st.units_mapped += (f->loc[u] != NO_LOC);
	read_mbr(f);
	return 0;
}

void thea_ftl_close(struct thea_ftl *f)
{
	THEA_FREE(f->loc); THEA_FREE(f->seq); THEA_FREE(f->scratch);
	f->loc = NULL; f->seq = NULL; f->scratch = NULL;
}

int thea_ftl_read_unit(struct thea_ftl *f, uint32_t unit, uint8_t buf[THEA_UNIT_SIZE])
{
	uint8_t *pl = f->pl;
	if (unit >= (f->units ? f->units : THEA_MAX_UNITS)) return -EIO_;
	uint32_t loc = f->loc[unit];
	if (loc == NO_LOC) { memset(buf, 0xff, THEA_UNIT_SIZE); return 0; }
	uint32_t blk = loc >> 6; unsigned pg = loc & 63;
	for (int half = 0; half < 2; half++) {
		int n = read_decode(f, blk + half, pg, pl, 1);
		if (n == -EIO_ || (n == THEA_PAGE_BAD_ECC && f->strict)) return -EIO_;
		memcpy(buf + half * THEA_DATA_SIZE, pl, THEA_DATA_SIZE);
	}
	return 0;
}

int thea_ftl_read(struct thea_ftl *f, uint64_t off, void *buf, size_t len)
{
	uint8_t *unit = f->unitbuf, *out = buf;
	uint64_t limit = (uint64_t)(f->units ? f->units : THEA_MAX_UNITS) * THEA_UNIT_SIZE;
	if (off > limit || len > limit - off) return -EIO_;
	while (len) {
		uint32_t u = (uint32_t)(off / THEA_UNIT_SIZE);
		size_t o = off % THEA_UNIT_SIZE, n = THEA_UNIT_SIZE - o;
		if (n > len) n = len;
		int rc = thea_ftl_read_unit(f, u, unit);
		if (rc) return rc;
		memcpy(out, unit + o, n);
		out += n; off += n; len -= n;
	}
	return 0;
}
