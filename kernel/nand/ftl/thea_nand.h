/* thea_nand: logical (read-only) access to the THEA1200 raw NAND.
 *
 * Portable C, no OS dependencies: the caller supplies a raw page reader (2176 bytes = 2048 data + 128 spare,
 * exactly what thea-nfc reads with the controller's ECC and randomizer off) and gets back
 *   - the descrambled, BCH-corrected pages        (thea_page_decode / thea_page_decode176)
 *   - the flash translation layer's logical map   (thea_ftl_open)
 *   - the logical image, 4 KB at a time           (thea_ftl_read_unit / thea_ftl_read)
 * Everything here is a port of the offline analysis in ../tools (see ../README.md and ../ecc-notes.md);
 * the host test checks it byte for byte against that analysis.  Nothing here ever writes to the chip.
 */
#ifndef THEA_NAND_H
#define THEA_NAND_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stddef.h>
#include <stdint.h>
#endif

#define THEA_DATA_SIZE       2048u
#define THEA_SPARE_SIZE      64u
#define THEA_RAW_SIZE        (THEA_DATA_SIZE + THEA_SPARE_SIZE)      /* 2112 */
#define THEA_RAW176          2176u                                   /* the real page: 2048 data + 128 spare (second codeword at 2112..2167) */
#define THEA_PAGES_PER_BLOCK 64u
#define THEA_BLOCKS          4096u
#define THEA_PAGES           (THEA_BLOCKS * THEA_PAGES_PER_BLOCK)    /* 262,144 */
#define THEA_UNIT_SIZE       4096u                                   /* one even page + its odd partner page */
#define THEA_MAX_UNITS       129024u                                 /* map capacity: 2048 block pairs x 63 data pages */
#define THEA_MAX_PARTS       16u
#define THEA_MAX_SKIPPED     32u

/* Page decode results (negative = no data). Otherwise the number of bit errors corrected. */
#define THEA_PAGE_ERASED   (-2)      /* erased: at most 16 zero bits in the raw page */
#define THEA_PAGE_BAD_ECC  (-1)      /* more than 32 bit errors in the covered part of the page */

/* Raw page reader. phys_page = block * 64 + page. Returns 0 on success, nonzero on I/O error. */
typedef int (*thea_read_raw_fn)(void *ctx, uint32_t phys_page, uint8_t raw[THEA_RAW176]);

/* Build the scrambler and BCH tables. Call once, before anything else. */
void thea_nand_init(void);

/* Descramble one raw page into plain[2112] (2048 data, then 64 spare: 8 tag bytes, 56 parity bytes) and
 * correct it with the page ECC. page_idx is the page number inside its block (0..63).
 * The ECC covers data bytes 0..1023 and the 8 tag bytes only; bytes 1024..2047 are never checked. */
int thea_page_decode(const uint8_t raw[THEA_RAW_SIZE], unsigned page_idx, uint8_t plain[THEA_RAW_SIZE]);

enum thea_scan_mode {
	THEA_SCAN_FOOTER = 0,    /* read each block's footer table (page 63): ~3 page reads per block pair; per-page fallback */
	THEA_SCAN_PAGES  = 1,    /* read the spare tag of every page: slow, the reference */
};

/* Like thea_page_decode, for the full 2176-byte page: both 1 KB codewords are checked and corrected. plain[] gets 2176 bytes
 * (2048 data, 8 tag bytes, 56 + 56 parity bytes, 8 raw bytes). Used by the fresh layout (our own boot area and root image). */
int thea_page_decode176(const uint8_t raw[THEA_RAW176], unsigned page_idx, uint8_t plain[THEA_RAW176]);

/* The reverse: the raw page to program for 2048 data bytes and 8 tag bytes, at page page_idx (0..63) of its block.
 * Encoding only; this library never writes to the chip. */
void thea_page_encode176(const uint8_t data[THEA_DATA_SIZE], const uint8_t tag[8], unsigned page_idx, uint8_t raw[THEA_RAW176]);

/* One entry of the sunxi partition table (the "softw411" MBR kept at the start of the logical image). */
struct thea_part {
	char name[17];
	uint64_t offset, size;           /* bytes; size 0 = "the rest of the disk" (UDISK), not exported */
};

struct thea_stats {
	uint64_t pages_read;
	uint64_t bits_corrected;
	uint64_t pages_bad_ecc;
	uint64_t pages_retried;          /* pages that failed to decode at the normal clock but decoded after a slower re-read */
	uint32_t pairs_used;             /* even/odd block pairs that carry data */
	uint32_t pairs_skipped_bad;      /* pairs left out as expected: boot0 and the boot package, and blocks marked bad */
	uint32_t pairs_rescued;          /* pairs whose page 0 was unreadable, identified by another page of the block */
	uint32_t pairs_unreadable;       /* unmarked pairs where no page would say what the pair holds: data may be missing, or come
	                                  * from an OLDER copy. Like scan_lost_pages, anything above 0 deserves a loud warning. */
	uint32_t scan_lost_pages;        /* pages whose tag could not be read at mount (ECC failure in a data block): their unit may
	                                  * be served from an OLDER copy. Anything above 0 deserves a loud warning. */
	uint32_t units_mapped;
	uint32_t units_multi;            /* units that exist in more than one place (rewrites) */
	uint32_t footer_fallbacks;       /* pairs scanned page by page because the footer was missing or unusable */
};

struct thea_ftl {
	thea_read_raw_fn read_raw;
	thea_read_raw_fn read_raw_slow;  /* optional: re-read a page more slowly for a read-retry; NULL disables it */
	void *ctx;
	uint32_t *loc;                   /* per logical unit: (even block << 6) | page, or 0xFFFFFFFF if unmapped */
	uint16_t *seq;                   /* per logical unit: sequence number of the winning copy */
	struct thea_stats st;
	uint32_t units;                  /* size of the logical image in 4 KiB units, from the partition table; 0 if none was found */
	unsigned nparts;                 /* partition table entries (0 if no valid copy of the MBR was found) */
	struct thea_part part[THEA_MAX_PARTS];
	uint16_t skipped[THEA_MAX_SKIPPED];   /* first even blocks of the pairs counted in pairs_skipped_bad */
	uint16_t unreadable;             /* even block of the first pair counted in pairs_unreadable */
	uint8_t *scratch;                /* working buffers (kept off the stack so this also fits kernel stacks) */
	uint8_t *raw, *pl, *pl2, *unitbuf;
	int strict;                      /* nonzero: reading a page with an uncorrectable ECC error fails (default 1) */
};

/* Not thread safe: the context owns its scratch buffers, so serialize all calls on one thea_ftl (the kernel driver holds a mutex). */
/* Scan the chip, build the logical map and read the partition table (f->nparts is 0 if no copy of the MBR passes its
 * magic and CRC check; the map is still usable then, up to THEA_MAX_UNITS). rd_slow re-reads a page that will not decode,
 * in the scan as well as later; NULL for none. Returns 0, or a negative errno-style value: check pairs_unreadable and
 * scan_lost_pages too. */
int  thea_ftl_open(struct thea_ftl *f, thea_read_raw_fn rd, thea_read_raw_fn rd_slow, void *ctx, enum thea_scan_mode mode);
void thea_ftl_close(struct thea_ftl *f);

/* Read logical unit n (4096 bytes). Unmapped units read as 0xFF. Returns 0 or a negative errno-style value. */
int  thea_ftl_read_unit(struct thea_ftl *f, uint32_t unit, uint8_t buf[THEA_UNIT_SIZE]);

/* Look up a partition by name; NULL if there is none or its size is 0. */
const struct thea_part *thea_ftl_find_part(const struct thea_ftl *f, const char *name);

/* Byte-granular read of the logical image. Returns 0 or a negative errno-style value. */
int  thea_ftl_read(struct thea_ftl *f, uint64_t off, void *buf, size_t len);

#endif
