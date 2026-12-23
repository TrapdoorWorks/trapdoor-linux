// SPDX-License-Identifier: Dual MIT/GPL
/*
 * The writable NAND region as an MTD device, so that UBI/UBIFS can run on it.
 *
 * Every address is relative to cfg->first and checked against cfg->nblocks, so nothing above this file can reach a
 * block outside the region. The only blocks touched beyond it are the THEA_MTD_BBT_BLOCKS that follow, for the
 * bad-block table. With cfg->write false no program or erase is sent at all.
 *
 * Page format: thea_page_encode176 / thea_page_decode176, tag ff 55 00 00 41 00 00 00 (data), ff 42 .. (table).
 *
 * Bad-block table: page 0 of a reserved block holds "THEABBT1", u32 sequence, u32 count, u32 crc32 of the entries,
 * then count u16 block numbers. An update goes to the reserved blocks that do NOT hold the newest copy (two copies),
 * so the previous table stays readable until the new one is complete.
 */
#include <linux/bitmap.h>
#include <linux/crc32.h>
#include <linux/module.h>
#include <linux/mtd/mtd.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/unaligned.h>
#include "thea_mtd.h"
#include "thea_mark.h"
#include "thea_pipe.h"

#define PAGE_BYTES   THEA_DATA_SIZE
#define BLOCK_BYTES  (PAGE_BYTES * THEA_PAGES_PER_BLOCK)
#define KIND_DATA    0x55
#define KIND_BBT     0x42
#define BBT_HDR      20
#define BBT_MAX      ((PAGE_BYTES - BBT_HDR) / 2)

struct thea_mtd {
	struct mtd_info mtd;
	const struct thea_chip_ops *ops;
	void *ctx;
	struct thea_mtd_config cfg;
	struct mutex lock;                       /* the buffers and the table */
	u8 *raw, *plain, *data;
	struct thea_pipe pipe;
	DECLARE_BITMAP(bad, THEA_BLOCKS);        /* physical block numbers */
	u32 bbt_seq;
	bool forgot;                             /* the stored marks were dropped: store the new table */
	unsigned bbt_holds;                      /* bit i: reserved block i holds the newest table */
};
static struct thea_mtd *tm;

/* one physical page into tm->plain; returns corrected bits, THEA_PAGE_ERASED, THEA_PAGE_BAD_ECC or -EIO as -5 */
static int page_in(struct thea_mtd *m, u32 pg)
{
	if (m->ops->read(m->ctx, pg, m->raw)) return -EIO;
	return thea_page_decode176(m->raw, pg % THEA_PAGES_PER_BLOCK, m->plain);
}

static int page_out(struct thea_mtd *m, u32 pg, const u8 *data, u8 kind)
{
	const u8 tag[8] = { 0xff, kind, 0, 0, 0x41, 0, 0, 0 };
	thea_page_encode176(data, tag, pg % THEA_PAGES_PER_BLOCK, m->raw);
	return m->ops->program(m->ctx, pg, m->raw);
}

/* ------------------------------------------------------------------ bad-block table */

/* no table stored yet: collect the blocks that carry a mark */
static void bbt_scan(struct thea_mtd *m)
{
	static const u8 pages[] = THEA_MARK_PAGES;

	for (unsigned b = m->cfg.first; b < m->cfg.first + m->cfg.nblocks + THEA_MTD_BBT_BLOCKS; b++)
		for (unsigned i = 0; i < ARRAY_SIZE(pages); i++)
			if (!m->ops->read(m->ctx, b * THEA_PAGES_PER_BLOCK + pages[i], m->raw) && thea_page_marked(m->raw)) {
				__set_bit(b, m->bad);
				break;
			}
}

static void bbt_load(struct thea_mtd *m)
{
	const unsigned base = m->cfg.first + m->cfg.nblocks;

	bitmap_zero(m->bad, THEA_BLOCKS);
	m->bbt_seq = 0;
	m->bbt_holds = 0;
	for (unsigned i = 0; i < THEA_MTD_BBT_BLOCKS; i++) {
		u32 seq, count;
		int n = page_in(m, (base + i) * THEA_PAGES_PER_BLOCK);
		if (n < 0 || m->plain[PAGE_BYTES + 1] != KIND_BBT || memcmp(m->plain, "THEABBT1", 8)) continue;
		seq = get_unaligned_le32(m->plain + 8);
		count = get_unaligned_le32(m->plain + 12);
		if (count > BBT_MAX || crc32(~0, m->plain + BBT_HDR, count * 2) != get_unaligned_le32(m->plain + 16)) continue;
		if (seq < m->bbt_seq) continue;
		if (seq > m->bbt_seq) {
			m->bbt_seq = seq;
			m->bbt_holds = 0;
			bitmap_zero(m->bad, THEA_BLOCKS);
			for (u32 k = 0; k < count; k++) {
				u16 b = get_unaligned_le16(m->plain + BBT_HDR + 2 * k);
				if (b < THEA_BLOCKS) __set_bit(b, m->bad);
			}
		}
		m->bbt_holds |= 1u << i;
	}
	if (!m->bbt_seq) bbt_scan(m);
	/* marks made while the reads could not be trusted: the number stays, so the new table outranks the one forgotten */
	m->forgot = m->bbt_seq && m->bbt_seq <= m->cfg.forget;
	if (m->forgot) bitmap_zero(m->bad, THEA_BLOCKS);
	for (unsigned i = 0; i < m->cfg.nbad; i++)
		if (m->cfg.bad[i] < THEA_BLOCKS) __set_bit(m->cfg.bad[i], m->bad);
}

static int bbt_save(struct thea_mtd *m)
{
	const unsigned base = m->cfg.first + m->cfg.nblocks;
	unsigned b, count = 0, written = 0, holds = 0;

	memset(m->data, 0xff, PAGE_BYTES);
	for_each_set_bit(b, m->bad, THEA_BLOCKS) {
		if (count == BBT_MAX) return -ENOSPC;
		put_unaligned_le16(b, m->data + BBT_HDR + 2 * count++);
	}
	memcpy(m->data, "THEABBT1", 8);
	put_unaligned_le32(m->bbt_seq + 1, m->data + 8);
	put_unaligned_le32(count, m->data + 12);
	put_unaligned_le32(crc32(~0, m->data + BBT_HDR, count * 2), m->data + 16);

	for (unsigned i = 0; i < THEA_MTD_BBT_BLOCKS && written < 2; i++) {
		unsigned blk = base + i;
		if (m->bbt_holds & (1u << i) || test_bit(blk, m->bad)) continue;
		if (m->ops->erase(m->ctx, blk) || page_out(m, blk * THEA_PAGES_PER_BLOCK, m->data, KIND_BBT)) {
			pr_warn("thea_mtd: block %u would not take the bad-block table\n", blk);
			continue;
		}
		holds |= 1u << i;
		written++;
	}
	if (!written) {
		pr_err("thea_mtd: the bad-block table could not be written\n");
		return -EIO;
	}
	m->bbt_seq++;
	m->bbt_holds = holds;
	return 0;
}

/* ------------------------------------------------------------------ MTD operations */

/* returns the worst page's corrected bit count; mtdcore turns that into -EUCLEAN at bitflip_threshold */
static int tm_read(struct mtd_info *mtd, loff_t from, size_t len, size_t *retlen, u_char *buf)
{
	struct thea_mtd *m = mtd->priv;
	int worst = 0, err = 0;

	mutex_lock(&m->lock);
	while (len && err != -EIO) {
		u32 pg0 = m->cfg.first * THEA_PAGES_PER_BLOCK + (u32)(from >> 11);
		unsigned count = min_t(u64, (((from & (PAGE_BYTES - 1)) + len - 1) >> 11) + 1, THEA_PIPE_PAGES);

		for (unsigned i = 0; i < count; i++) m->pipe.pages[i] = pg0 + i;
		thea_pipe_start(&m->pipe, m->pipe.pages, count);
		for (unsigned i = 0; i < count; i++) {
			unsigned off = from & (PAGE_BYTES - 1);
			size_t n = min_t(size_t, len, PAGE_BYTES - off);
			const u8 *raw = thea_pipe_next(&m->pipe);
			int bits = raw ? thea_page_decode176(raw, (pg0 + i) % THEA_PAGES_PER_BLOCK, m->plain) : -EIO;

			thea_pipe_done(&m->pipe);
			if (bits == THEA_PAGE_ERASED) {
				memset(buf, 0xff, n);            /* stray zero bits of an erased page must not reach UBIFS */
			} else if (bits == THEA_PAGE_BAD_ECC) {
				mtd->ecc_stats.failed++;
				memcpy(buf, m->plain + off, n);
				err = -EBADMSG;
			} else if (bits < 0) {
				err = -EIO;
				break;
			} else {
				mtd->ecc_stats.corrected += bits;
				worst = max(worst, bits);        /* both halves together: errs on the side of moving the data early */
				memcpy(buf, m->plain + off, n);
			}
			buf += n; from += n; len -= n; *retlen += n;
		}
		thea_pipe_finish(&m->pipe);
	}
	mutex_unlock(&m->lock);
	return err ? err : min(worst, (int)mtd->ecc_strength);
}

static int tm_write(struct mtd_info *mtd, loff_t to, size_t len, size_t *retlen, const u_char *buf)
{
	struct thea_mtd *m = mtd->priv;
	int ret = 0;

	if ((to | len) & (PAGE_BYTES - 1)) return -EINVAL;
	mutex_lock(&m->lock);
	while (len) {
		u32 pg = m->cfg.first * THEA_PAGES_PER_BLOCK + (u32)(to >> 11);
		if (test_bit(pg / THEA_PAGES_PER_BLOCK, m->bad)) { ret = -EIO; break; }
		ret = page_out(m, pg, buf, KIND_DATA);
		if (ret) break;
		buf += PAGE_BYTES; to += PAGE_BYTES; len -= PAGE_BYTES; *retlen += PAGE_BYTES;
	}
	mutex_unlock(&m->lock);
	return ret;
}

static int tm_erase(struct mtd_info *mtd, struct erase_info *ei)
{
	struct thea_mtd *m = mtd->priv;
	int ret = 0;

	if (!m->cfg.write) return -EROFS;
	mutex_lock(&m->lock);
	for (u64 a = ei->addr; a < ei->addr + ei->len; a += BLOCK_BYTES) {
		unsigned blk = m->cfg.first + (unsigned)(a / BLOCK_BYTES);
		ret = test_bit(blk, m->bad) ? -EIO : m->ops->erase(m->ctx, blk);
		if (ret) { ei->fail_addr = a; break; }
	}
	mutex_unlock(&m->lock);
	return ret;
}

static int tm_isbad(struct mtd_info *mtd, loff_t ofs)
{
	struct thea_mtd *m = mtd->priv;
	return test_bit(m->cfg.first + (unsigned)(ofs / BLOCK_BYTES), m->bad);
}

static int tm_markbad(struct mtd_info *mtd, loff_t ofs)
{
	struct thea_mtd *m = mtd->priv;
	unsigned blk = m->cfg.first + (unsigned)(ofs / BLOCK_BYTES);
	int ret = 0;

	mutex_lock(&m->lock);
	if (!test_and_set_bit(blk, m->bad)) {
		pr_warn("thea_mtd: marking block %u bad\n", blk);
		mtd->ecc_stats.badblocks++;
		ret = bbt_save(m);
	}
	mutex_unlock(&m->lock);
	return ret;
}

int thea_mtd_attach(const struct thea_chip_ops *ops, void *ctx, const struct thea_mtd_config *cfg)
{
	struct thea_mtd *m;
	int ret;

	if (tm) return -EBUSY;
	if (!cfg->nblocks || cfg->first + cfg->nblocks + THEA_MTD_BBT_BLOCKS > THEA_BLOCKS) return -EINVAL;
	m = kzalloc(sizeof *m, GFP_KERNEL);
	if (!m) return -ENOMEM;
	m->raw = kmalloc(THEA_RAW176, GFP_KERNEL);
	m->plain = kmalloc(THEA_RAW176, GFP_KERNEL);
	m->data = kmalloc(PAGE_BYTES, GFP_KERNEL);
	if (!m->raw || !m->plain || !m->data) { ret = -ENOMEM; goto fail; }
	m->ops = ops; m->ctx = ctx; m->cfg = *cfg;
	mutex_init(&m->lock);
	ret = thea_pipe_init(&m->pipe, ops->read, ctx);
	if (ret) goto fail;
	thea_nand_init();
	bbt_load(m);
	if (m->forgot && cfg->write) {
		pr_warn("thea_mtd: the marks of table %u are dropped\n", m->bbt_seq);
		bbt_save(m);
	} else if (!m->bbt_seq && cfg->write && bitmap_weight(m->bad, THEA_BLOCKS) <= THEA_MARK_MAX) {
		bbt_save(m);                    /* the first table: what the scan and the "bad" list found */
	}

	m->mtd.name = "thea_data";
	m->mtd.owner = THIS_MODULE;
	m->mtd.priv = m;
	m->mtd.type = MTD_NANDFLASH;
	m->mtd.flags = cfg->write ? MTD_CAP_NANDFLASH : 0;
	m->mtd.size = (u64)cfg->nblocks * BLOCK_BYTES;
	m->mtd.erasesize = BLOCK_BYTES;
	m->mtd.writesize = PAGE_BYTES;
	m->mtd.writebufsize = PAGE_BYTES;
	m->mtd.oobsize = 0;
	m->mtd.ecc_strength = 32;
	m->mtd.ecc_step_size = 1024;
	m->mtd.bitflip_threshold = 24;
	m->mtd._read = tm_read;
	m->mtd._block_isbad = tm_isbad;
	m->mtd._erase = tm_erase;                /* mtdcore insists on it; it refuses when the device is read-only */
	if (cfg->write) {
		m->mtd._write = tm_write;
		m->mtd._block_markbad = tm_markbad;
	}
	for (unsigned b = cfg->first; b < cfg->first + cfg->nblocks; b++)
		if (test_bit(b, m->bad)) m->mtd.ecc_stats.badblocks++;

	ret = mtd_device_register(&m->mtd, NULL, 0);
	if (ret) goto fail;
	tm = m;
	pr_info("thea_mtd: blocks %u..%u, %u bad, table sequence %u, %s\n", cfg->first, cfg->first + cfg->nblocks - 1,
		m->mtd.ecc_stats.badblocks, m->bbt_seq, cfg->write ? "writable" : "read-only");
	return 0;
fail:
	thea_pipe_exit(&m->pipe);
	kfree(m->raw); kfree(m->plain); kfree(m->data); kfree(m);
	return ret;
}

int thea_mtd_detach(void)
{
	struct thea_mtd *m = tm;
	int ret;

	if (!m) return 0;
	ret = mtd_device_unregister(&m->mtd);
	if (ret) return ret;
	tm = NULL;
	thea_pipe_exit(&m->pipe);
	kfree(m->raw); kfree(m->plain); kfree(m->data); kfree(m);
	return 0;
}
