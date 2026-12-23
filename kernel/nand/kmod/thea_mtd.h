/* SPDX-License-Identifier: Dual MIT/GPL */
/* The writable NAND region as an MTD device (for UBI). Design: docs/design/nand-write-support.md. */
#ifndef THEA_MTD_H
#define THEA_MTD_H
#include <linux/types.h>
#include "thea_nand.h"

#define THEA_MTD_BBT_BLOCKS 4            /* reserved for the bad-block table, directly after the MTD region */

/* The chip underneath. Pages and blocks are physical. program and erase return -EIO when the chip reports a failure. */
struct thea_chip_ops {
	int (*read)(void *ctx, u32 page, u8 raw[THEA_RAW176]);
	int (*program)(void *ctx, u32 page, const u8 raw[THEA_RAW176]);
	int (*erase)(void *ctx, u32 block);
};

struct thea_mtd_config {
	unsigned first;                  /* first physical block of the MTD device */
	unsigned nblocks;                /* its length; the THEA_MTD_BBT_BLOCKS blocks after it hold the bad-block table */
	bool write;                      /* false: no program or erase is ever sent */
	const unsigned *bad;             /* blocks known to be bad, whatever the on-chip table says */
	unsigned nbad;
	u32 forget;                      /* drop the marks of a stored table numbered this or lower, and store a new one */
};

int  thea_mtd_attach(const struct thea_chip_ops *ops, void *ctx, const struct thea_mtd_config *cfg);
int  thea_mtd_detach(void);              /* -EBUSY while UBI is attached */
#endif
