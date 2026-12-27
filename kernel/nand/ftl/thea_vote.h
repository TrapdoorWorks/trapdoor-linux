/* thea_vote: double read of a raw page with a 5-read majority vote on a mismatch.
 * Raw reads of this NAND occasionally flip a bit. Both codewords of the page are ECC-corrected on the data path
 * (thea_page_decode176), so a single flip is normally corrected there; voting is a cheap first line that resolves a
 * flip that differs between reads before ECC even runs. A stored flip (the same on every read) is left to the ECC. */
#ifndef THEA_VOTE_H
#define THEA_VOTE_H
#include "thea_nand.h"

struct thea_vote {
	int votes;                       /* 1: single read.  2: read twice; on a mismatch read up to 5 times and vote */
	uint64_t pages;                  /* pages delivered */
	uint64_t raw_reads;              /* raw reads issued */
	uint64_t mismatches;             /* pages whose two reads differed */
	uint64_t no_majority;            /* pages where some byte had no strict majority among the 5 reads */
	uint8_t *buf;                    /* 5 pages of scratch */
};

int  thea_vote_init(struct thea_vote *v, int votes);          /* 0 or a negative errno-style value */
void thea_vote_free(struct thea_vote *v);
/* Read page phys_page through rd(ctx, ...) with voting. Returns 0, or the reader's nonzero error. */
int  thea_vote_read(struct thea_vote *v, thea_read_raw_fn rd, void *ctx, uint32_t phys_page, uint8_t raw[THEA_RAW176]);
#endif
