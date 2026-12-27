// SPDX-License-Identifier: Dual MIT/GPL
/*
 * thea_nand_blk: the THEA1200's logical NAND as read-only block devices (one per partition of the sunxi MBR).
 *
 * The flash translation layer, ECC and scrambler come from ../ftl/thea_nand.c; this file is the kernel glue: a page
 * backend, a mutex-serialized blk-mq queue, and one gendisk per partition (the kernel cannot parse the sunxi MBR itself).
 *
 * Backends:
 *   raw_dev=<path>   test backend: a file or block device holding the whole 2176-byte pages, as a backup has them
 *                    (2112-byte dumps will not do), used under QEMU to test everything but the controller
 *   (default)        the H6 NDFC controller, a platform driver bound to "retrogames,thea1200-nand" (thea_nfc.c)
 */
#include <linux/module.h>
#include <linux/blkdev.h>
#include <linux/blk-mq.h>
#include <linux/fs.h>
#include <linux/file.h>
#include <linux/highmem.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/platform_device.h>
#include "thea_nand.h"
#include "thea_blk.h"

static char *raw_dev;
module_param(raw_dev, charp, 0444);
MODULE_PARM_DESC(raw_dev, "test backend: file or block device with the raw NAND pages (2176 bytes each)");
static bool force;
module_param(force, bool, 0444);
MODULE_PARM_DESC(force, "attach even if some page tags or whole block pairs were unreadable at mount (stale data possible)");

struct thea_dev;
struct thea_disk {
	struct thea_dev *dev;
	struct gendisk *disk;
	struct blk_mq_tag_set set;
	u64 off, size;
};

struct thea_dev {
	struct mutex lock;                 /* the library and the controller are not reentrant */
	struct thea_ftl ftl;
	int major;
	struct thea_disk *disks[THEA_MAX_PARTS];
};
static struct thea_dev *thea;
static struct file *raw_file;                          /* test backend only */

static int thea_raw_read(void *ctx, uint32_t pg, uint8_t *raw)
{
	loff_t pos = (loff_t)pg * THEA_RAW176;
	ssize_t n = kernel_read(raw_file, raw, THEA_RAW176, &pos);
	return n == THEA_RAW176 ? 0 : -EIO;
}

static blk_status_t thea_queue_rq(struct blk_mq_hw_ctx *hctx, const struct blk_mq_queue_data *bd)
{
	struct request *rq = bd->rq;
	struct thea_disk *td = rq->q->queuedata;
	struct thea_dev *d = td->dev;
	struct req_iterator iter;
	struct bio_vec bv;
	blk_status_t st = BLK_STS_OK;
	u64 pos;

	blk_mq_start_request(rq);
	if (req_op(rq) != REQ_OP_READ) {                    /* read-only: nothing else is ever done */
		blk_mq_end_request(rq, BLK_STS_NOTSUPP);
		return BLK_STS_OK;
	}
	pos = (u64)blk_rq_pos(rq) << SECTOR_SHIFT;
	mutex_lock(&d->lock);
	rq_for_each_segment(bv, rq, iter) {
		void *dst = bvec_kmap_local(&bv);
		int err = thea_ftl_read(&d->ftl, td->off + pos, dst, bv.bv_len);
		kunmap_local(dst);
		if (err) {
			pr_err_ratelimited("thea_nand_blk: read of %u bytes at 0x%llx failed (uncorrectable NAND page)\n",
					   bv.bv_len, (unsigned long long)pos);
			st = BLK_STS_IOERR;
			break;
		}
		pos += bv.bv_len;
	}
	mutex_unlock(&d->lock);
	blk_mq_end_request(rq, st);
	return BLK_STS_OK;
}

static const struct blk_mq_ops thea_mq_ops = { .queue_rq = thea_queue_rq };
static const struct block_device_operations thea_fops = { .owner = THIS_MODULE };

static void thea_del_disk(struct thea_disk *td)
{
	if (!td) return;
	if (td->disk) { del_gendisk(td->disk); put_disk(td->disk); }
	blk_mq_free_tag_set(&td->set);
	kfree(td);
}

static int thea_add_disk(struct thea_dev *d, unsigned idx, const struct thea_part *p)
{
	struct queue_limits lim = {
		.logical_block_size  = THEA_UNIT_SIZE,
		.physical_block_size = THEA_UNIT_SIZE,
		.max_hw_sectors      = 256,                     /* 128 KiB */
	};
	struct thea_disk *td = kzalloc(sizeof *td, GFP_KERNEL);
	struct gendisk *disk;
	int ret;

	if (!td) return -ENOMEM;
	td->dev = d; td->off = p->offset; td->size = p->size;
	td->set.ops = &thea_mq_ops;
	td->set.nr_hw_queues = 1;
	td->set.queue_depth = 16;
	td->set.numa_node = NUMA_NO_NODE;
	td->set.flags = BLK_MQ_F_BLOCKING;                 /* queue_rq sleeps on the mutex and in the backend */
	td->set.driver_data = td;
	ret = blk_mq_alloc_tag_set(&td->set);
	if (ret) { kfree(td); return ret; }

	disk = blk_mq_alloc_disk(&td->set, &lim, td);
	if (IS_ERR(disk)) { ret = PTR_ERR(disk); blk_mq_free_tag_set(&td->set); kfree(td); return ret; }
	td->disk = disk;
	disk->major = d->major;
	disk->first_minor = idx;
	disk->minors = 1;
	disk->flags |= GENHD_FL_NO_PART;
	disk->fops = &thea_fops;
	disk->private_data = td;
	snprintf(disk->disk_name, DISK_NAME_LEN, "thea_%s", p->name);
	set_capacity(disk, td->size >> SECTOR_SHIFT);
	set_disk_ro(disk, true);
	ret = add_disk(disk);
	if (ret) { put_disk(disk); td->disk = NULL; thea_del_disk(td); return ret; }
	d->disks[idx] = td;
	pr_info("thea_nand_blk: %s: %llu MiB at 0x%llx, read-only\n", disk->disk_name,
		(unsigned long long)(td->size >> 20), (unsigned long long)td->off);
	return 0;
}

void thea_blk_detach(void)
{
	struct thea_dev *d = thea;
	if (!d) return;
	pr_warn("thea_nand_blk: %llu pages read, %llu bits corrected, %llu uncorrectable, %llu recovered by a slower re-read\n",
		(unsigned long long)d->ftl.st.pages_read, (unsigned long long)d->ftl.st.bits_corrected,
		(unsigned long long)d->ftl.st.pages_bad_ecc, (unsigned long long)d->ftl.st.pages_retried);
	for (unsigned i = 0; i < THEA_MAX_PARTS; i++) thea_del_disk(d->disks[i]);
	if (d->major > 0) unregister_blkdev(d->major, "thea");
	thea_ftl_close(&d->ftl);
	kfree(d);
	thea = NULL;
}
EXPORT_SYMBOL_GPL(thea_blk_detach);

int thea_blk_attach(thea_read_raw_fn rd, thea_read_raw_fn rd_slow, void *ctx)
{
	struct thea_dev *d;
	int ret;

	if (thea) return -EBUSY;
	d = kzalloc(sizeof *d, GFP_KERNEL);
	if (!d) return -ENOMEM;
	thea = d;
	mutex_init(&d->lock);

	thea_nand_init();
	pr_info("thea_nand_blk: scanning the NAND\n");
	ret = thea_ftl_open(&d->ftl, rd, rd_slow, ctx, THEA_SCAN_FOOTER);   /* rd_slow: read-retry for marginal pages, NULL for none */
	if (ret) { pr_err("thea_nand_blk: scan failed: %d\n", ret); goto fail; }
	pr_info("thea_nand_blk: %u units mapped from %u block pairs, %llu bits corrected, %u pairs skipped, %u identified by a later page, %u unreadable, %u lost tags\n",
		d->ftl.st.units_mapped, d->ftl.st.pairs_used, (unsigned long long)d->ftl.st.bits_corrected,
		d->ftl.st.pairs_skipped_bad, d->ftl.st.pairs_rescued, d->ftl.st.pairs_unreadable, d->ftl.st.scan_lost_pages);
	if (!d->ftl.nparts) { pr_err("thea_nand_blk: no valid partition table in the image\n"); ret = -ENODEV; goto fail; }
	if (d->ftl.st.scan_lost_pages && !force) {
		pr_err("thea_nand_blk: %u page tags were unreadable: some units would come from an older copy; refusing (force=1 overrides)\n",
		       d->ftl.st.scan_lost_pages);
		ret = -EIO; goto fail;
	}
	if (d->ftl.st.pairs_unreadable && !force) {
		pr_err("thea_nand_blk: %u block pairs cannot be read and carry no bad mark (the first is block %u): data may be missing or old; refusing (force=1 overrides)\n",
		       d->ftl.st.pairs_unreadable, d->ftl.unreadable);
		ret = -EIO; goto fail;
	}
	d->major = register_blkdev(0, "thea");
	if (d->major < 0) { ret = d->major; d->major = 0; goto fail; }
	for (unsigned i = 0, idx = 0; i < d->ftl.nparts; i++) {
		const struct thea_part *p = &d->ftl.part[i];
		if (!p->size || (p->offset | p->size) % THEA_UNIT_SIZE) continue;
		ret = thea_add_disk(d, idx++, p);
		if (ret) goto fail;
	}
	return 0;
fail:
	thea_blk_detach();
	return ret;
}
EXPORT_SYMBOL_GPL(thea_blk_attach);

static bool use_raw;

static void __exit thea_exit(void)
{
	if (use_raw) {
		thea_blk_detach();
		filp_close(raw_file, NULL);
	} else {
		platform_driver_unregister(&thea_nfc_driver);      /* its remove() detaches */
	}
}

static int __init thea_init(void)
{
	int ret;

	if (!raw_dev)
		return platform_driver_register(&thea_nfc_driver);

	raw_file = filp_open(raw_dev, O_RDONLY | O_LARGEFILE, 0);
	if (IS_ERR(raw_file)) {
		ret = PTR_ERR(raw_file);
		pr_err("thea_nand_blk: cannot open %s: %d\n", raw_dev, ret);
		return ret;
	}
	pr_info("thea_nand_blk: test backend %s\n", raw_dev);
	ret = thea_blk_attach(thea_raw_read, NULL, NULL);     /* file backend: no clock to slow, so no read-retry */
	if (ret) { filp_close(raw_file, NULL); return ret; }
	use_raw = true;
	return 0;
}

module_init(thea_init);
module_exit(thea_exit);
MODULE_DESCRIPTION("Read-only block devices for the THEA1200's NAND");
MODULE_LICENSE("Dual MIT/GPL");
