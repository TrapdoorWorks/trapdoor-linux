// SPDX-License-Identifier: GPL-2.0+
/*
 * thea_nand: U-Boot command for the THEA1200's NAND (H6 NDFC), a port of docs/nand/tools/thea-nfc.c.
 *
 *   thea_nand id
 *   thea_nand rd <addr> <first-page> <count> [v]      pages decoded like the stock driver does: descrambled and BCH corrected,
 *                                                     2048 plain data bytes per page to <addr> (the 8 tag bytes are only printed)
 *   thea_nand load <first-block>                      read the THEA boot area (see docs/nand/tools/mk_thea_image.py), check its crc32, copy
 *                                                     the items to their load addresses; sets bootargs and thea_initrd_size
 *   thea_nand read <addr> <first-page> <count> [v]    raw pages (2048 data + 64 spare each, no ECC, no randomizer) to <addr>;
 *                                                     with 'v' also print crc32 and the first bytes of every page
 *
 * Read only: only RESET (0xFF), READ ID (0x90) and READ (0x00 .. 0x30) are ever sent to the chip.
 * Whatever boot0 left in the controller is reset first, so this does not depend on the boot path.
 */
#include <command.h>
#include <console.h>
#include <log.h>
#include <mapmem.h>
#include <env.h>
#include <vsprintf.h>
#include <asm/io.h>
#include <linux/delay.h>
#include <u-boot/crc.h>

#define CCU_BASE 0x03001000UL
#define PIO_BASE 0x0300B000UL
#define NFC_BASE 0x04011000UL

#define NFC_CTL      0x00
#define NFC_ST       0x04
#define NFC_ADDR_LO  0x14
#define NFC_ADDR_HI  0x18
#define NFC_CNT      0x20
#define NFC_CMD      0x24
#define NFC_ECC_CTL  0x34
#define NFC_RAM0     0x400

#define CTL_EN       (1u << 0)
#define CTL_RESET    (1u << 1)
#define ST_CMD_INT   (1u << 1)
#define ST_FIFO_FULL (1u << 3)

#define CMD_ADR_NUM(n)  (((n) - 1) << 16)
#define CMD_SEND_ADR    (1u << 19)
#define CMD_DATA_TRANS  (1u << 21)
#define CMD_SEND_CMD1   (1u << 22)
#define CMD_WAIT_FLAG   (1u << 23)

#define PAGE_DATA 2048
#define PAGE_SPARE 64
#define PAGE_RAW (PAGE_DATA + PAGE_SPARE)

static inline u32 nrd(unsigned int o) { return readl(NFC_BASE + o); }
static inline void nwr(unsigned int o, u32 v) { writel(v, NFC_BASE + o); }

/* the front lights and the power button */
#include "thea_leds.h"

static int wait_cmd(const char *what)
{
	for (long i = 0; i < 20000000; i++) {
		if (nrd(NFC_ST) & ST_CMD_INT) {
			nwr(NFC_ST, ST_CMD_INT);
			return 0;
		}
	}
	printf("thea_nand: timeout waiting for %s (ST=0x%08x)\n", what, nrd(NFC_ST));
	return -1;
}

static int send(u32 cmd, const char *what)
{
	for (long i = 0; i < 1000000 && (nrd(NFC_ST) & ST_FIFO_FULL); i++)
		;
	nwr(NFC_ST, ST_CMD_INT);
	nwr(NFC_CMD, cmd);
	return wait_cmd(what);
}

static int hw_init(void)
{
	/* clocks: MBUS gate open, NAND bus reset released, module clock = PLL_PERI0 / 64 */
	writel(0xFFFFFFFF, CCU_BASE + 0x804);
	writel(0, CCU_BASE + 0x82C);
	writel(0, CCU_BASE + 0x810);
	writel(0x81000107, CCU_BASE + 0x810);
	writel(0x00010001, CCU_BASE + 0x82C);

	/* PC0..PC15 -> function 2 (nand), pull-ups on CE0 (PC3) and RB0 (PC5), drive level 1 */
	writel(0x22222222, PIO_BASE + 0x48);
	writel(0x22222222, PIO_BASE + 0x4C);
	writel((readl(PIO_BASE + 0x50) & ~0xF) | 0x2, PIO_BASE + 0x50);
	writel((readl(PIO_BASE + 0x64) & ~0xC40u) | 0x440, PIO_BASE + 0x64);
	writel(0x55555555, PIO_BASE + 0x5C);

	nwr(NFC_CTL, CTL_RESET);
	for (long i = 0; i < 1000000 && (nrd(NFC_CTL) & CTL_RESET); i++)
		;
	if (nrd(NFC_CTL) & CTL_RESET) {
		printf("thea_nand: controller reset did not complete\n");
		return -1;
	}
	nwr(NFC_CTL, CTL_EN);					/* 8-bit bus, CE0, RB0 */
	nwr(NFC_ECC_CTL, nrd(NFC_ECC_CTL) & ~((1u << 0) | (1u << 9)));	/* raw: no ECC, no randomizer */
	nwr(NFC_ST, 0xFFFF);
	return 0;
}

static int chip_reset(void)
{
	return send(CMD_SEND_CMD1 | CMD_WAIT_FLAG | 0xFF, "reset");
}

static int read_id(u8 id[8])
{
	if (chip_reset() || send(CMD_SEND_CMD1 | 0x90, "cmd 90"))
		return -1;
	nwr(NFC_ADDR_LO, 0);
	if (send(CMD_SEND_ADR | CMD_ADR_NUM(1), "addr"))
		return -1;
	nwr(NFC_CNT, 8);
	if (send(CMD_DATA_TRANS, "data"))
		return -1;
	for (int i = 0; i < 8; i += 4) {
		u32 w = nrd(NFC_RAM0 + i);

		memcpy(id + i, &w, 4);
	}
	return 0;
}

static int read_page(u32 row, u8 *out)
{
	if (send(CMD_SEND_CMD1 | 0x00, "cmd 00"))
		return -1;
	nwr(NFC_ADDR_LO, row << 16);	/* column 0 in the low half, row bits 15:0 in the high half */
	nwr(NFC_ADDR_HI, row >> 16);
	if (send(CMD_SEND_ADR | CMD_ADR_NUM(5), "addr"))
		return -1;
	if (send(CMD_SEND_CMD1 | CMD_WAIT_FLAG | 0x30, "cmd 30"))
		return -1;
	for (int off = 0; off < PAGE_RAW; off += 1024) {
		int n = PAGE_RAW - off < 1024 ? PAGE_RAW - off : 1024;

		nwr(NFC_CNT, n);
		if (send(CMD_DATA_TRANS, "data"))
			return -1;
		for (int i = 0; i < n; i += 4) {
			u32 w = nrd(NFC_RAM0 + i);

			memcpy(out + off + i, &w, 4);
		}
	}
	return 0;
}


/* ---- software descrambler and BCH(t=32, GF(2^14)) decoder, see docs/nand/tools/ecc_bch.py for the derivation ---- */

/* start value of the 15-bit LFSR (recurrence s[n] = s[n-14] ^ s[n-15], bits LSB first) per page index in the block;
 * every 1 KB of data restarts it, and the 64 spare bytes continue the recurrence after the first 1 KB's 8192 bits */
static const u16 scr_seed[64] = {
	0x7ecf, 0x0e38, 0x72f2, 0x13b9, 0x12da, 0x441d, 0x71d3, 0x674b, 0x0bd4, 0x1405, 0x1614, 0x44c3, 0x02b8, 0x0b7a, 0x749d, 0x762d,
	0x05b3, 0x1f98, 0x2450, 0x7bc4, 0x6c08, 0x237b, 0x5c4d, 0x373b, 0x7f6d, 0x7118, 0x62c0, 0x2ee9, 0x78e7, 0x71d9, 0x72ec, 0x49a8,
	0x3f20, 0x5096, 0x2b2d, 0x0988, 0x48fb, 0x5665, 0x1319, 0x077d, 0x735b, 0x69f4, 0x18ad, 0x6ddb, 0x24e0, 0x4a53, 0x071e, 0x2a7f,
	0x508e, 0x4bca, 0x26d8, 0x302c, 0x00dd, 0x4dad, 0x1797, 0x6a9e, 0x5314, 0x450a, 0x2420, 0x54b5, 0x2887, 0x32c3, 0x7d9b, 0x589c,
};

/* generator polynomial without its x^448 term, 64-bit words, least significant first */
static const u64 bch_g[7] = {
	0x292afb7ec578a26fULL, 0xdf3578ef926fc161ULL, 0xe4aed707db445a0aULL, 0x307ebb6b3867e81aULL,
	0xbcf5f168dfe882afULL, 0x6f2646030528a5b0ULL, 0xd1db50ef5b393d15ULL,
};

#define GF_N 16383
#define BCH_N 448		/* parity bits */
#define MSG_BITS 8256		/* 1024 data bytes + 8 tag bytes */

static u16 gf_exp[2 * GF_N + 2], gf_log[16384];
static int gf_ready;

static void gf_init(void)
{
	u32 v = 1;

	for (int i = 0; i < GF_N; i++) {
		gf_exp[i] = v;
		gf_log[v] = i;
		v <<= 1;
		if (v >> 14)
			v ^= 0x5803;
	}
	for (int i = GF_N; i < 2 * GF_N + 2; i++)
		gf_exp[i] = gf_exp[i - GF_N];
	gf_ready = 1;
}

/* keystream for page index idx: 2048 data bytes and 64 spare bytes */
static void keystream(int idx, u8 *kd, u8 *ks)
{
	static u8 bit[8192 + 512];
	u32 seed = scr_seed[idx];

	for (int i = 0; i < 15; i++)
		bit[i] = (seed >> i) & 1;
	for (int n = 15; n < 8192 + 512; n++)
		bit[n] = bit[n - 14] ^ bit[n - 15];
	for (int i = 0; i < 1024; i++) {
		u8 b = 0;

		for (int j = 0; j < 8; j++)
			b |= bit[i * 8 + j] << j;
		kd[i] = kd[i + 1024] = b;
	}
	for (int i = 0; i < 64; i++) {
		u8 b = 0;

		for (int j = 0; j < 8; j++)
			b |= bit[8192 + i * 8 + j] << j;
		ks[i] = b;
	}
}

static inline u8 rev8(u8 b)
{
	b = (b & 0xF0) >> 4 | (b & 0x0F) << 4;
	b = (b & 0xCC) >> 2 | (b & 0x33) << 2;
	b = (b & 0xAA) >> 1 | (b & 0x55) << 1;
	return b;
}

/* remainder of (data bytes then tag bytes, each byte LSB first) * x^448 mod g, as 7 words */
static void bch_rem(const u8 *d, int dlen, const u8 *tag, u64 r[7])
{
	for (int i = 0; i < 7; i++)
		r[i] = 0;
	for (int k = 0; k < dlen + 8; k++) {
		u8 b = k < dlen ? d[k] : tag[k - dlen];

		for (int i = 0; i < 8; i++) {
			u64 fb = (r[6] >> 63) ^ ((b >> i) & 1);

			for (int w = 6; w > 0; w--)
				r[w] = (r[w] << 1) | (r[w - 1] >> 63);
			r[0] <<= 1;
			if (fb)
				for (int w = 0; w < 7; w++)
					r[w] ^= bch_g[w];
		}
	}
}

/* returns -1 if not correctable, else the number of corrected bits; flips them in d (data) */
static int bch_fix(const u64 x[7], u8 *d)
{
	static u16 S[65], C[66], B[66], T[66];
	int L = 0, m = 1, nroots = 0;
	u16 b = 1;

	for (int i = 1; i <= 64; i++) {
		u16 s = 0;

		for (int k = 0; k < BCH_N; k++)
			if ((x[k / 64] >> (k % 64)) & 1)
				s ^= gf_exp[(i * k) % GF_N];
		S[i] = s;
	}
	memset(C, 0, sizeof(C)); memset(B, 0, sizeof(B));
	C[0] = B[0] = 1;
	for (int n = 0; n < 64; n++) {
		u16 dd = S[n + 1];

		for (int i = 1; i <= L; i++)
			if (C[i] && S[n + 1 - i])
				dd ^= gf_exp[gf_log[C[i]] + gf_log[S[n + 1 - i]]];
		if (!dd) {
			m++;
			continue;
		}
		memcpy(T, C, sizeof(C));
		u16 coef = gf_exp[(gf_log[dd] - gf_log[b] + GF_N) % GF_N];

		for (int i = 0; i + m < 66; i++)
			if (B[i])
				C[i + m] ^= gf_exp[gf_log[coef] + gf_log[B[i]]];
		if (2 * L <= n) {
			L = n + 1 - L;
			memcpy(B, T, sizeof(B));
			b = dd;
			m = 1;
		} else {
			m++;
		}
	}
	if (L > 32)
		return -1;
	for (int e = 0; e < BCH_N + MSG_BITS; e++) {
		u16 s = C[0];

		for (int i = 1; i <= L; i++)
			if (C[i])
				s ^= gf_exp[(gf_log[C[i]] - (int)((i * (u32)e) % GF_N) + GF_N) % GF_N];
		if (s)
			continue;
		nroots++;
		if (e >= BCH_N) {
			int j = MSG_BITS - 1 - (e - BCH_N);

			if (j < 8192)
				d[j / 8] ^= 1 << (j % 8);
		}
	}
	return nroots == L ? nroots : -1;
}

/* raw page (2112 bytes) at physical page number `page` -> 2048 plain data bytes in out, 8 tag bytes in tag.
 * returns the number of corrected bits, -1 if uncorrectable, -2 if the page is erased */
static int decode_page(const u8 *raw, u32 page, u8 *out, u8 *tag)
{
	static u8 kd[2048], ks[64], sp[64];
	u64 r[7], x[7];
	int idx = page & 63, fixed;
	bool erased = true;

	if (!gf_ready)
		gf_init();
	for (int i = 0; i < PAGE_RAW && erased; i++)
		if (raw[i] != 0xff)
			erased = false;
	if (erased) {
		memset(out, 0xff, 2048);
		memset(tag, 0xff, 8);
		return -2;
	}
	keystream(idx, kd, ks);
	for (int i = 0; i < 2048; i++)
		out[i] = raw[i] ^ kd[i];
	for (int i = 0; i < 64; i++)
		sp[i] = raw[2048 + i] ^ ks[i];
	memcpy(tag, sp, 8);
	bch_rem(out, 1024, sp, r);
	/* stored parity: spare bytes 8..63, each bit-reversed, read as a big-endian 448-bit number */
	for (int w = 0; w < 7; w++) {
		u64 v = 0;

		for (int i = 0; i < 8; i++)
			v = (v << 8) | rev8(sp[8 + (6 - w) * 8 + i]);
		x[w] = r[w] ^ v;
	}
	if (!(x[0] | x[1] | x[2] | x[3] | x[4] | x[5] | x[6]))
		return 0;
	fixed = bch_fix(x, out);
	return fixed;
}

#define STAGE_ADDR 0x52000000UL
#define STAGE_MAX  (64UL << 20)

/* the THEA boot area: blocks first.., 1024 payload bytes per page, see mk_thea_image.py */
static int load_area(u32 first)
{
	static u8 raw[PAGE_RAW], plain[2048];
	u8 *stage = map_sysmem(STAGE_ADDR, STAGE_MAX);
	u32 total = 0, got = 0, seq = 0, scanned = 0, nfix = 0, nbits = 0, skipped = 0;
	u8 tag[8];
	int c;

	if (hw_init() || chip_reset())
		return -1;
	for (u32 b = first; scanned < 2048 && (!total || got < total); b++, scanned++) {
		led_tick();
		if (read_page(b * 64, raw))
			return -1;
		c = decode_page(raw, b * 64, plain, tag);
		if (c < 0 || tag[0] != 0xff || tag[1] != 0x54 || tag[4] != 0x41 || ((tag[2] << 8) | tag[3]) != seq) {
			if (b == first && c != -2 && c != -1)
				printf("thea_nand: block %u is not the start of a boot area (tag %02x%02x%02x%02x%02x)\n", b, tag[0], tag[1], tag[2], tag[3], tag[4]);
			skipped++;
			continue;
		}
		for (int p = 0; p < 64; p++) {
			if (p) {
				led_tick();
				if (read_page(b * 64 + p, raw))
					return -1;
				c = decode_page(raw, b * 64 + p, plain, tag);
				if (c < 0) {
					printf("thea_nand: block %u page %d is not readable (%d)\n", b, p, c);
					return -1;
				}
			}
			if (c > 0) {
				nfix++;
				nbits += c;
			}
			if (total && got >= total)
				break;
			if (got + 1024 > STAGE_MAX)
				return -1;
			memcpy(stage + got, plain, 1024);
			got += 1024;
			if (got == 1024) {
				if (memcmp(stage, "THEABOOT", 8) || *(u32 *)(stage + 8) != 1) {
					printf("thea_nand: bad boot area header\n");
					return -1;
				}
				total = *(u32 *)(stage + 16);
				if (total < 1024 || total > STAGE_MAX) {
					printf("thea_nand: bad boot area length %u\n", total);
					return -1;
				}
			}
		}
		seq++;
	}
	if (!total || got < total) {
		printf("thea_nand: boot area incomplete (%u of %u bytes)\n", got, total);
		return -1;
	}
	u32 crc = crc32(0, stage + 1024, total - 1024);

	if (crc != *(u32 *)(stage + 20)) {
		printf("thea_nand: boot area crc32 is %08x, expected %08x\n", crc, *(u32 *)(stage + 20));
		return -1;
	}
	printf("thea_nand: boot area ok: %u bytes in %u blocks (%u skipped), %u pages corrected (%u bits)\n", total, seq, skipped, nfix, nbits);
	for (u32 i = 0; i < *(u32 *)(stage + 12); i++) {
		u8 *it = stage + 32 + i * 32;
		u32 off = *(u32 *)(it + 16), len = *(u32 *)(it + 20);
		u64 addr = *(u64 *)(it + 24);

		if (off + len > total)
			return -1;
		if (!strcmp((char *)it, "bootargs"))
			env_set("bootargs", (char *)stage + off);
		else if (addr)
			memcpy(map_sysmem(addr, len), stage + off, len);
		if (!strcmp((char *)it, "initramfs"))
			env_set_hex("thea_initrd_size", len);
		printf("  %-10s %8u bytes -> 0x%llx\n", (char *)it, len, addr);
	}
	return 0;
}

static int do_thea_nand(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	if (argc < 2)
		return CMD_RET_USAGE;
	if (hw_init())
		return CMD_RET_FAILURE;

	if (!strcmp(argv[1], "id")) {
		u8 id[8];

		if (read_id(id))
			return CMD_RET_FAILURE;
		printf("NAND ID: %02x %02x %02x %02x %02x %02x %02x %02x\n", id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7]);
		return CMD_RET_SUCCESS;
	}
	if (!strcmp(argv[1], "load") && argc >= 3) {
		led_load_begin();
		return load_area(dectoul(argv[2], NULL)) ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
	}
	if (!strcmp(argv[1], "wait"))
		return led_wait() ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
	if (!strcmp(argv[1], "fail")) {
		led_fail();
		return CMD_RET_SUCCESS;
	}
	if (!strcmp(argv[1], "rd") && argc >= 5) {
		static u8 raw[PAGE_RAW];
		ulong addr = hextoul(argv[2], NULL);
		u32 first = dectoul(argv[3], NULL), count = dectoul(argv[4], NULL);
		bool verbose = argc > 5 && argv[5][0] == 'v';
		u8 *dst = (u8 *)map_sysmem(addr, count * 2048);
		u32 nfix = 0, nbad = 0, nerased = 0, nbits = 0;
		u8 tag[8];

		if (chip_reset())
			return CMD_RET_FAILURE;
		for (u32 i = 0; i < count; i++) {
			int c;

			if (read_page(first + i, raw)) {
				printf("thea_nand: read failed at page %u\n", first + i);
				return CMD_RET_FAILURE;
			}
			c = decode_page(raw, first + i, dst + (size_t)i * 2048, tag);
			if (c == -2) nerased++;
			else if (c < 0) nbad++;
			else if (c > 0) { nfix++; nbits += c; }
			if (verbose || c == -1)
				printf("page %u %s crc32 %08x tag %02x%02x%02x%02x%02x%02x%02x%02x\n", first + i,
				       c == -2 ? "erased" : c == -1 ? "UNCORRECTABLE" : c ? "corrected" : "clean",
				       crc32(0, dst + (size_t)i * 2048, 2048), tag[0], tag[1], tag[2], tag[3], tag[4], tag[5], tag[6], tag[7]);
		}
		printf("thea_nand: %u pages from %u to 0x%lx: %u corrected (%u bits), %u erased, %u uncorrectable\n", count, first, addr, nfix, nbits, nerased, nbad);
		return nbad ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
	}
	if (!strcmp(argv[1], "read") && argc >= 5) {
		ulong addr = hextoul(argv[2], NULL);
		u32 first = dectoul(argv[3], NULL), count = dectoul(argv[4], NULL);
		bool verbose = argc > 5 && argv[5][0] == 'v';
		u8 *dst = (u8 *)map_sysmem(addr, count * PAGE_RAW);

		if (chip_reset())
			return CMD_RET_FAILURE;
		for (u32 i = 0; i < count; i++) {
			u8 *p = dst + (size_t)i * PAGE_RAW;

			if (read_page(first + i, p)) {
				printf("thea_nand: failed at page %u\n", first + i);
				return CMD_RET_FAILURE;
			}
			if (verbose)
				printf("page %u crc32 %08x : %02x %02x %02x %02x %02x %02x %02x %02x\n", first + i, crc32(0, p, PAGE_RAW),
				       p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
		}
		printf("thea_nand: read %u pages from page %u to 0x%lx\n", count, first, addr);
		return CMD_RET_SUCCESS;
	}
	return CMD_RET_USAGE;
}

U_BOOT_CMD(thea_nand, 6, 0, do_thea_nand,
	   "THEA1200 NAND (read only)",
	   "id\n"
	   "thea_nand read <addr> <first-page> <count> [v] - raw pages (2112 bytes each)\n"
	   "thea_nand load <first-block> - load the boot area (kernel, initramfs, dtb, bootargs) from the NAND\n"
	   "thea_nand wait - floppy light solid until the power button (returns at once if pressed while loading)\n"
	   "thea_nand fail - flicker the floppy light (loading failed)\n"
	   "thea_nand rd <addr> <first-page> <count> [v] - descrambled, ECC corrected, 2048 data bytes per page");
