// SPDX-License-Identifier: Dual MIT/GPL
/*
 * thea_nand_blk, "fresh" layout: our own self-describing block runs (the NAND boot area and the root image) as one read-only disk.
 *
 * The stock layout needs the stock flash translation layer (thea_blk.c). The fresh layout does not: it is a run of good blocks
 * from block <fresh_start> up. Every page of a block carries the 8-byte tag  ff <kind> <seq hi> <seq lo> 41 00 00 00  in its spare
 * area; block number n of the run has seq n, and a block whose page 0 does not carry the next expected seq is skipped (bad,
 * unverified or stale), so bad blocks need no table. Each page holds <fresh_payload> bytes (2048, or 1024 for the boot area).
 *
 * Block 0 of a root run is a header: "THEAROOT", u32 version (1), u32 number of blocks including the header, u64 image bytes.
 * The disk is the image bytes that follow (from block 1). With fresh_nblocks set there is no header and the whole run is the disk
 * (used to read the boot area back for a test).
 *
 * Pages are read at their real size (2176 bytes) and both BCH codewords are checked and corrected in software
 * (thea_page_decode176). Nothing here writes to the chip.
 *
 * Module parameters (all read-only after load): layout=fresh (this file is idle otherwise), fresh_start=240, fresh_kind=0x52 ('R'),
 * fresh_payload=2048, fresh_nblocks=0, fresh_end=4096, fresh_name=root.
 * layout=none gives no read-only disk at all, only the MTD device.
 */
#include <linux/module.h>
#include <linux/blkdev.h>
#include <linux/blk-mq.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/unaligned.h>
#include "thea_nand.h"
#include "thea_blk.h"
#include "thea_pipe.h"

static char *layout;
module_param(layout, charp, 0444);
MODULE_PARM_DESC(layout, "\"fresh\": expose our own block run (boot area / root image) instead of the stock layout");
static uint fresh_start = 240;
module_param(fresh_start, uint, 0444);
MODULE_PARM_DESC(fresh_start, "first physical block of the run");
static uint fresh_end = THEA_BLOCKS;
module_param(fresh_end, uint, 0444);
MODULE_PARM_DESC(fresh_end, "one past the last physical block to look at");
static uint fresh_kind = 0x52;
module_param(fresh_kind, uint, 0444);
MODULE_PARM_DESC(fresh_kind, "tag kind byte: 0x52 root image, 0x54 boot area");
static uint fresh_payload = 2048;
module_param(fresh_payload, uint, 0444);
MODULE_PARM_DESC(fresh_payload, "payload bytes per page: 2048 (root image) or 1024 (boot area)");
static uint fresh_nblocks;
module_param(fresh_nblocks, uint, 0444);
MODULE_PARM_DESC(fresh_nblocks, "number of blocks in the run; 0 = read it from the THEAROOT header in block 0");
static char *fresh_name = "root";
module_param(fresh_name, charp, 0444);
MODULE_PARM_DESC(fresh_name, "disk name suffix: /dev/thea_<name>");

struct thea_fresh {
	struct mutex lock;
	thea_read176_fn rd;
	void *ctx;
	uint8_t *raw, *plain, *plain2;
	struct thea_pipe pipe;               /* fetches a request's pages ahead of the decoding */
	uint32_t cached;                    /* physical page number held in plain[], or ~0 */
	uint16_t *map;                      /* run block number -> physical block */
	unsigned nblk;                      /* blocks in the run, header included */
	u64 lbytes, data_off, size;         /* bytes per run block, where the disk starts, disk size */
	struct gendisk *disk;
	struct blk_mq_tag_set set;
	int major;
	u64 pages, corrected, bad;
};
static struct thea_fresh *tf;

bool thea_fresh_wanted(void)
{
	return layout && !strcmp(layout, "fresh");
}

bool thea_fresh_none(void)
{
	return layout && !strcmp(layout, "none");
}

static bool tag_ok(const uint8_t *pl, unsigned seq)
{
	return pl[2048] == 0xff && pl[2049] == fresh_kind && pl[2052] == 0x41 &&
	       (((unsigned)pl[2050] << 8) | pl[2051]) == seq;
}

/* decode the raw page read from physical page pg into f->plain */
static int fresh_decode(struct thea_fresh *f, const uint8_t *raw, uint32_t pg, unsigned seq)
{
	int n;
	f->cached = ~0u;
	if (!raw) { pr_err_ratelimited("thea_nand_blk: page %u: the controller read failed\n", pg); return -EIO; }
	n = thea_page_decode176(raw, pg % THEA_PAGES_PER_BLOCK, f->plain);
	f->pages++;
	if (n < 0) { f->bad++; pr_err_ratelimited("thea_nand_blk: page %u: uncorrectable (%d)\n", pg, n); return -EIO; }
	f->corrected += n;
	if (!tag_ok(f->plain, seq)) {
		f->bad++;
		pr_err_ratelimited("thea_nand_blk: page %u: tag %02x %02x %02x %02x %02x, expected seq %u\n", pg,
				   f->plain[2048], f->plain[2049], f->plain[2050], f->plain[2051], f->plain[2052], seq);
		return -EIO;
	}
	f->cached = pg;
	return 0;
}

/* the physical page holding page k of the run */
static uint32_t fresh_phys(const struct thea_fresh *f, u64 k)
{
	return f->map[k / THEA_PAGES_PER_BLOCK] * THEA_PAGES_PER_BLOCK + k % THEA_PAGES_PER_BLOCK;
}

static blk_status_t fresh_queue_rq(struct blk_mq_hw_ctx *hctx, const struct blk_mq_queue_data *bd)
{
	struct request *rq = bd->rq;
	struct thea_fresh *f = rq->q->queuedata;
	struct req_iterator iter;
	struct bio_vec bv;
	blk_status_t st = BLK_STS_OK;
	u64 pos = f->data_off + ((u64)blk_rq_pos(rq) << SECTOR_SHIFT);
	u64 end = pos + blk_rq_bytes(rq);
	u64 first, last, k;
	unsigned count = 0;
	bool skip_first;

	blk_mq_start_request(rq);
	first = div_u64(pos, fresh_payload);
	last = div_u64(end - 1, fresh_payload);
	if (req_op(rq) != REQ_OP_READ || end <= pos || last >= (u64)f->nblk * THEA_PAGES_PER_BLOCK ||
	    last - first + 1 > THEA_PIPE_PAGES) {
		blk_mq_end_request(rq, req_op(rq) != REQ_OP_READ ? BLK_STS_NOTSUPP : BLK_STS_IOERR);
		return BLK_STS_OK;
	}
	mutex_lock(&f->lock);
	skip_first = f->cached == fresh_phys(f, first);        /* the last request ended inside this page */
	for (k = first + skip_first; k <= last; k++) f->pipe.pages[count++] = fresh_phys(f, k);
	thea_pipe_start(&f->pipe, f->pipe.pages, count);

	k = skip_first ? first : ~0ull;                        /* the run page now in f->plain */
	rq_for_each_segment(bv, rq, iter) {
		u8 *dst = bvec_kmap_local(&bv);
		for (unsigned done = 0; done < bv.bv_len; ) {
			u32 po;
			u64 want = div_u64_rem(pos, fresh_payload, &po);
			unsigned len = min_t(unsigned, bv.bv_len - done, fresh_payload - po);

			if (want != k) {
				const u8 *raw = thea_pipe_next(&f->pipe);
				int err = fresh_decode(f, raw, fresh_phys(f, want), want / THEA_PAGES_PER_BLOCK);
				thea_pipe_done(&f->pipe);
				if (err) { st = BLK_STS_IOERR; break; }
				k = want;
			}
			memcpy(dst + done, f->plain + po, len);
			done += len; pos += len;
		}
		kunmap_local(dst);
		if (st) break;
	}
	thea_pipe_finish(&f->pipe);
	mutex_unlock(&f->lock);
	blk_mq_end_request(rq, st);
	return BLK_STS_OK;
}

static const struct blk_mq_ops fresh_mq_ops = { .queue_rq = fresh_queue_rq };
static const struct block_device_operations fresh_fops = { .owner = THIS_MODULE };

void thea_fresh_detach(void)
{
	struct thea_fresh *f = tf;
	if (!f) return;
	if (f->disk) { del_gendisk(f->disk); put_disk(f->disk); blk_mq_free_tag_set(&f->set); }
	if (f->major > 0) unregister_blkdev(f->major, "thea_fresh");
	thea_pipe_exit(&f->pipe);
	kfree(f->raw); kfree(f->plain); kfree(f->plain2); kfree(f->map);
	kfree(f);
	tf = NULL;
}
EXPORT_SYMBOL_GPL(thea_fresh_detach);

/* walk the run: find block seq 0, 1, 2 ... in physical order */
static int fresh_scan(struct thea_fresh *f)
{
	unsigned seq = 0, want = fresh_nblocks ? fresh_nblocks : 1, skipped = 0;

	for (unsigned b = fresh_start; b < fresh_end && seq < want; b++) {
		int n;
		if (f->rd(f->ctx, b * THEA_PAGES_PER_BLOCK, f->raw)) { skipped++; continue; }
		n = thea_page_decode176(f->raw, 0, f->plain);
		if (n < 0 || !tag_ok(f->plain, seq)) { skipped++; continue; }
		f->corrected += n;
		/* a block whose program failed part-way (it stays on the chip with a good page 0) must not pass: its last page is still erased */
		if (f->rd(f->ctx, b * THEA_PAGES_PER_BLOCK + THEA_PAGES_PER_BLOCK - 1, f->raw) ||
		    thea_page_decode176(f->raw, THEA_PAGES_PER_BLOCK - 1, f->plain2) < 0 || !tag_ok(f->plain2, seq)) { skipped++; continue; }
		f->map[seq++] = b;
		if (seq == 1 && !fresh_nblocks) {                       /* the THEAROOT header */
			if (memcmp(f->plain, "THEAROOT", 8) || get_unaligned_le32(f->plain + 8) != 1) {
				pr_err("thea_nand_blk: block %u has the right tag but no THEAROOT header\n", b);
				return -EINVAL;
			}
			want = get_unaligned_le32(f->plain + 12);
			f->size = get_unaligned_le64(f->plain + 16);
			if (want < 2 || want > THEA_BLOCKS) { pr_err("thea_nand_blk: bad block count %u in the header\n", want); return -EINVAL; }
		}
	}
	if (seq < want) {
		pr_err("thea_nand_blk: found %u of %u blocks of the run (kind 0x%02x from block %u): refusing\n", seq, want, fresh_kind, fresh_start);
		return -EIO;
	}
	f->nblk = want;
	f->lbytes = (u64)fresh_payload * THEA_PAGES_PER_BLOCK;
	if (fresh_nblocks) { f->data_off = 0; f->size = f->lbytes * want; }
	else {
		f->data_off = f->lbytes;
		if (f->size > f->lbytes * (want - 1)) { pr_err("thea_nand_blk: header says %llu bytes but only %u blocks\n", f->size, want - 1); return -EINVAL; }
	}
	pr_info("thea_nand_blk: fresh run: %u blocks from block %u (%u skipped), %llu bytes, %llu bits corrected\n",
		f->nblk, fresh_start, skipped, f->size, f->corrected);
	return 0;
}

int thea_fresh_attach(thea_read176_fn rd, void *ctx)
{
	struct queue_limits lim = {
		.logical_block_size  = 512,
		.physical_block_size = 2048,
		.max_hw_sectors      = 256,
	};
	struct thea_fresh *f;
	int ret;

	if (tf) return -EBUSY;
	if (fresh_payload != 2048 && fresh_payload != 1024) return -EINVAL;
	f = kzalloc(sizeof *f, GFP_KERNEL);
	if (!f) return -ENOMEM;
	tf = f;
	mutex_init(&f->lock);
	f->rd = rd; f->ctx = ctx; f->cached = ~0u;
	f->raw = kmalloc(THEA_RAW176, GFP_KERNEL);
	f->plain = kmalloc(THEA_RAW176, GFP_KERNEL);
	f->plain2 = kmalloc(THEA_RAW176, GFP_KERNEL);
	f->map = kcalloc(THEA_BLOCKS, sizeof *f->map, GFP_KERNEL);
	if (!f->raw || !f->plain || !f->plain2 || !f->map) { ret = -ENOMEM; goto fail; }

	ret = thea_pipe_init(&f->pipe, (thea_pipe_read_fn)rd, ctx);
	if (ret) goto fail;
	thea_nand_init();
	ret = fresh_scan(f);
	if (ret) goto fail;

	f->major = register_blkdev(0, "thea_fresh");
	if (f->major < 0) { ret = f->major; f->major = 0; goto fail; }
	f->set.ops = &fresh_mq_ops;
	f->set.nr_hw_queues = 1;
	f->set.queue_depth = 16;
	f->set.numa_node = NUMA_NO_NODE;
	f->set.flags = BLK_MQ_F_BLOCKING;
	f->set.driver_data = f;
	ret = blk_mq_alloc_tag_set(&f->set);
	if (ret) goto fail;
	f->disk = blk_mq_alloc_disk(&f->set, &lim, f);
	if (IS_ERR(f->disk)) { ret = PTR_ERR(f->disk); f->disk = NULL; blk_mq_free_tag_set(&f->set); goto fail; }
	f->disk->major = f->major;
	f->disk->first_minor = 0;
	f->disk->minors = 1;
	f->disk->flags |= GENHD_FL_NO_PART;
	f->disk->fops = &fresh_fops;
	f->disk->private_data = f;
	snprintf(f->disk->disk_name, DISK_NAME_LEN, "thea_%s", fresh_name);
	set_capacity(f->disk, f->size >> SECTOR_SHIFT);
	set_disk_ro(f->disk, true);
	ret = add_disk(f->disk);
	if (ret) { put_disk(f->disk); f->disk = NULL; blk_mq_free_tag_set(&f->set); goto fail; }
	pr_info("thea_nand_blk: %s: %llu KiB, read-only\n", f->disk->disk_name, (unsigned long long)(f->size >> 10));
	return 0;
fail:
	thea_fresh_detach();
	return ret;
}
EXPORT_SYMBOL_GPL(thea_fresh_attach);
