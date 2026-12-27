/* SPDX-License-Identifier: Dual MIT/GPL */
#ifndef THEA_BLK_H
#define THEA_BLK_H
#include <linux/device.h>
#include "thea_nand.h"

/* Scan the NAND through rd(ctx, ...) and create one read-only disk per partition. rd is always called with the
 * block layer's mutex held, so it needs no locking against block I/O (it may need its own for other callers). */
int  thea_blk_attach(thea_read_raw_fn rd, thea_read_raw_fn rd_slow, void *ctx);
void thea_blk_detach(void);

/* The fresh layout (thea_fresh.c): our own block runs (boot area, root image) as one read-only disk, read at the real 2176-byte page size */
typedef int (*thea_read176_fn)(void *ctx, uint32_t phys_page, uint8_t raw[THEA_RAW176]);
bool thea_fresh_wanted(void);
bool thea_fresh_none(void);
int  thea_fresh_attach(thea_read176_fn rd, void *ctx);
void thea_fresh_detach(void);

/* The controller backend, a platform driver (thea_nfc.c) */
extern struct platform_driver thea_nfc_driver;
#endif
