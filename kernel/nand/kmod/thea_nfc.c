// SPDX-License-Identifier: Dual MIT/GPL
/*
 * The H6 NAND flash controller (NDFC) as a raw page source for thea_nand_blk.
 *
 * Reading uses RESET (0xFF), READ ID (0x90), READ STATUS (0x70) and READ (0x00 .. 0x30). Program and erase are in
 * thea_nfc_prog.h, reachable only through the MTD device with mtd=1 write=1, and limited there to the data blocks. The
 * controller's ECC and randomizer are left off; the library
 * does both in software because the stock firmware's scheme is not the controller's (docs/nand/ecc-notes.md).
 *
 * The register layout is the classic A10/A23 one; the sequence mirrors docs/nand/ftl/nfc_reader.c (userspace, proven on
 * the board). Clocks, reset and pins come from the device tree node "retrogames,thea1200-nand" (docs/mainline/make_dts.py).
 * Polling only: a page read is about 100 microseconds of controller time.
 */
#include <linux/clk.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reset.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/unaligned.h>
#include "thea_nand.h"
#include "thea_vote.h"
#include "thea_blk.h"
#if IS_ENABLED(CONFIG_MTD)
#include "thea_mtd.h"
#endif

#define NFC_CTL      0x00
#define NFC_ST       0x04
#define NFC_TIMING_F 0x10
#define NFC_ADDR_LO  0x14
#define NFC_ADDR_HI  0x18
#define NFC_CNT      0x20
#define NFC_CMD      0x24
#define NFC_ECC_CTL  0x34
#define NFC_RAM0     0x400

#define CTL_EN       BIT(0)
#define CTL_RESET    BIT(1)
#define ST_CMD_INT   BIT(1)
#define ST_FIFO_FULL BIT(3)

#define CMD_ADR_NUM(n)  (((n) - 1) << 16)
#define CMD_SEND_ADR    BIT(19)
#define CMD_DATA_TRANS  BIT(21)
#define CMD_SEND_CMD1   BIT(22)
#define CMD_WAIT_FLAG   BIT(23)
#define ECC_EN          BIT(0)
#define ECC_RANDOM_EN   BIT(9)

#define CMD_TIMEOUT_US  50000           /* a read busy time is ~25-100 us; this only catches a dead chip */

static uint votes = 2;
module_param(votes, uint, 0444);
MODULE_PARM_DESC(votes, "1: read each page once; 2: read twice and vote on a mismatch (default, see docs/nand/README.md)");
static ulong clk_hz = 37500000;
module_param(clk_hz, ulong, 0444);
MODULE_PARM_DESC(clk_hz, "NAND module clock; 37500000 matches the userspace tool (0x81000107), 9375000 is the slower setting");

#if IS_ENABLED(CONFIG_MTD)
static bool mtd;
module_param(mtd, bool, 0444);
MODULE_PARM_DESC(mtd, "also expose blocks mtd_first.. as the MTD device \"thea_data\" (read-only unless write=1)");
static bool write;
module_param(write, bool, 0444);
MODULE_PARM_DESC(write, "allow program and erase on the MTD device and its bad-block table (mtd=1, mtd_first >= 512)");
static bool pkg;
module_param(pkg, bool, 0600);
MODULE_PARM_DESC(pkg, "allow writing our boot loader copy, blocks 8..17, through debugfs update176 (set by thea-loader while it runs)");
static bool chain;
module_param(chain, bool, 0600);
MODULE_PARM_DESC(chain, "allow writing our own boot chain, block 0 and blocks 480..511, through debugfs update176 (set by thea-chain while it runs)");
static bool update;
module_param(update, bool, 0600);
MODULE_PARM_DESC(update, "allow writing the boot area, blocks 64..479, through debugfs update176 (set by thea-update while it runs)");
static ulong write_clk_hz = 9375000;
module_param(write_clk_hz, ulong, 0444);
MODULE_PARM_DESC(write_clk_hz, "NAND module clock during program and erase");
static ulong read_retry_clk_hz = 9375000;
module_param(read_retry_clk_hz, ulong, 0644);
MODULE_PARM_DESC(read_retry_clk_hz, "slower module clock used to re-read a page that will not decode (block-device read-retry); 0 disables the retry");
static uint mtd_first = 512;
module_param(mtd_first, uint, 0444);
static uint mtd_nblocks = 3580;
module_param(mtd_nblocks, uint, 0444);
static uint bbt_forget;
module_param(bbt_forget, uint, 0444);
MODULE_PARM_DESC(bbt_forget, "drop the bad-block marks of a stored table with this sequence number or lower (false marks)");
static bool install;
module_param(install, bool, 0400);
MODULE_PARM_DESC(install, "allow writing every block that is not known bad, through debugfs update176 (the installer)");
/* bad blocks come from their marks on the chip and the stored table; this adds ones that carry no mark */
static uint known_bad[128];
static int known_bad_count;
module_param_array_named(bad, known_bad, uint, &known_bad_count, 0400);
MODULE_PARM_DESC(bad, "more bad blocks: never erased or written");
static uint retest;
module_param(retest, uint, 0600);
MODULE_PARM_DESC(retest, "one of the known bad blocks that may be erased and programmed while a person tests it (0: none)");

static bool allow_unknown_nand;
module_param(allow_unknown_nand, bool, 0444);
MODULE_PARM_DESC(allow_unknown_nand, "continue even if the NAND ID is not the known 98 dc 91 15 76 (for machines built with a different flash chip); the ID is always logged and recorded");
#endif

/* The controller's own DMA (H6/H616 "MDMA", register names as in mainline sunxi_nand.c). One descriptor per transfer. */
#define NFC_MDMA_DLBA  0x200
#define NFC_MDMA_STA   0x204
#define MDMA_DONE      BIT(0)
#define DESC_LAST      BIT(2)
#define DESC_FIRST     BIT(3)
#define CTL_RAM_METHOD BIT(14)           /* data goes by DMA, not through the controller RAM */
#define CTL_DMA_NORMAL BIT(15)           /* clear for the internal DMA */
#define CMD_DATA_SWAP  BIT(26)

struct mdma_desc { __le32 config, size, buf, next; };

static bool dma;
module_param(dma, bool, 0444);
MODULE_PARM_DESC(dma, "read page data by DMA, if a self-test at probe returns the same bytes as programmed I/O");

/* mainline only uses this DMA for ECC page reads, so how to run a raw transfer is found by trying at probe */
static const struct { u32 flags; unsigned chunk; } dma_modes[] = {
	{ 0, THEA_RAW176 }, { 0, 1024 }, { CMD_DATA_SWAP, THEA_RAW176 }, { CMD_DATA_SWAP, 1024 },
};

/* Page and block geometry. onfi says it came from the chip's ONFI parameter page; otherwise it is the built-in one. */
struct thea_geom {
	u32 page_bytes;          /* data bytes per page */
	u32 spare_bytes;         /* spare (OOB) bytes per page */
	u32 pages_per_block;
	u32 blocks;
	bool onfi;
};

struct thea_nfc {
	struct device *dev;
	void __iomem *base;
	struct mutex lock;               /* the controller and the vote scratch are one resource */
	struct thea_vote vote;
	struct clk *ahb, *mod, *mbus;
	struct reset_control *rst;
	struct dentry *dbg;
	u8 id[8];                        /* the chip's READ ID answer, kept for debugfs "id" and the backup's .details */
	struct thea_geom geom;           /* page/block geometry: the built-in one, or what ONFI reported */
	u32 dbg_page;
	int dma_mode;                    /* index into dma_modes, or -1: programmed I/O */
	struct mdma_desc *desc;
	u32 wr_first, wr_count;          /* the only blocks program and erase may touch (empty: read-only) */
	dma_addr_t desc_dma;
	u8 *bounce;
};

static inline u32 nr(struct thea_nfc *n, unsigned off) { return readl(n->base + off); }
static inline void nw(struct thea_nfc *n, unsigned off, u32 v) { writel(v, n->base + off); }

static int nfc_wait_cmd(struct thea_nfc *n)
{
	u32 st;
	int ret = readl_poll_timeout_atomic(n->base + NFC_ST, st, st & ST_CMD_INT, 1, CMD_TIMEOUT_US);
	if (!ret) nw(n, NFC_ST, ST_CMD_INT);
	return ret;
}

static int nfc_send(struct thea_nfc *n, u32 cmd)
{
	u32 st;
	if (readl_poll_timeout_atomic(n->base + NFC_ST, st, !(st & ST_FIFO_FULL), 1, CMD_TIMEOUT_US)) return -ETIMEDOUT;
	nw(n, NFC_ST, ST_CMD_INT);
	nw(n, NFC_CMD, cmd);
	return nfc_wait_cmd(n);
}

static void nfc_ctl_reset(struct thea_nfc *n)
{
	u32 v;
	nw(n, NFC_CTL, CTL_RESET);
	readl_poll_timeout_atomic(n->base + NFC_CTL, v, !(v & CTL_RESET), 1, 10000);
	nw(n, NFC_CTL, CTL_EN);                                   /* 8-bit bus, CE0, RB0 */
	nw(n, NFC_ECC_CTL, nr(n, NFC_ECC_CTL) & ~(ECC_EN | ECC_RANDOM_EN));   /* raw: no ECC, no randomizer */
	nw(n, NFC_ST, 0xFFFF);
}

static void nfc_copy_out(struct thea_nfc *n, u8 *dst, unsigned len)
{
	for (unsigned i = 0; i < len; i += 4)
		put_unaligned_le32(readl(n->base + NFC_RAM0 + i), dst + i);
}

static int nfc_read_id(struct thea_nfc *n, u8 id[8])
{
	int ret = nfc_send(n, CMD_SEND_CMD1 | CMD_WAIT_FLAG | 0xFF);        /* RESET */
	if (!ret) ret = nfc_send(n, CMD_SEND_CMD1 | 0x90);                   /* READ ID */
	if (ret) return ret;
	nw(n, NFC_ADDR_LO, 0);
	ret = nfc_send(n, CMD_SEND_ADR | CMD_ADR_NUM(1));
	if (ret) return ret;
	nw(n, NFC_CNT, 8);
	ret = nfc_send(n, CMD_DATA_TRANS);
	if (ret) return ret;
	nfc_copy_out(n, id, 8);
	return 0;
}

/* READ PARAMETER PAGE (0xEC): the chip's ONFI geometry. Best-effort — any trouble, or a chip that does not answer
 * ONFI, leaves g untouched and returns false, so the driver falls back to the built-in geometry and is never blocked.
 * Offsets are the ONFI standard: 80 data bytes/page (u32), 84 spare/page (u16), 92 pages/block (u32), 96 blocks/LUN
 * (u32), 100 LUN count (u8). The controller streams raw bytes; the signature "ONFI" at 0..3 guards against a bad read. */
static bool nfc_read_onfi(struct thea_nfc *n, struct thea_geom *g)
{
	u8 *p = kmalloc(256, GFP_KERNEL);
	bool ok = false;

	if (!p) return false;
	if (nfc_send(n, CMD_SEND_CMD1 | 0xEC)) goto out;                 /* READ PARAMETER PAGE */
	nw(n, NFC_ADDR_LO, 0);
	if (nfc_send(n, CMD_SEND_ADR | CMD_ADR_NUM(1) | CMD_WAIT_FLAG)) goto out;   /* one address cycle, wait for ready */
	nw(n, NFC_CNT, 256);
	if (nfc_send(n, CMD_DATA_TRANS)) goto out;
	nfc_copy_out(n, p, 256);
	if (p[0] == 'O' && p[1] == 'N' && p[2] == 'F' && p[3] == 'I') {
		u32 luns = p[100] ? p[100] : 1;
		g->page_bytes = get_unaligned_le32(p + 80);
		g->spare_bytes = get_unaligned_le16(p + 84);
		g->pages_per_block = get_unaligned_le32(p + 92);
		g->blocks = get_unaligned_le32(p + 96) * luns;
		g->onfi = true;
		ok = g->page_bytes && g->spare_bytes && g->pages_per_block && g->blocks;
	}
out:
	nfc_ctl_reset(n);        /* leave the controller clean for the next op, whatever happened above */
	kfree(p);
	return ok;
}

/* the chip's status byte: bit 6 ready, bit 7 not write protected, bit 0 last program or erase failed */
static int nfc_read_status(struct thea_nfc *n)
{
	int ret = nfc_send(n, CMD_SEND_CMD1 | 0x70);
	if (ret) return ret;
	nw(n, NFC_CNT, 1);
	ret = nfc_send(n, CMD_DATA_TRANS);
	return ret ? ret : nr(n, NFC_RAM0) & 0xff;
}

#if IS_ENABLED(CONFIG_MTD)
#include "thea_mark.h"
static int thea_nfc_read176(void *ctx, uint32_t pg, uint8_t *raw);
#include "thea_nfc_prog.h"
#endif

/* the data phase of a page read by DMA */
static int nfc_dma_in(struct thea_nfc *n, u8 *out, unsigned total, int mode)
{
	const u32 flags = dma_modes[mode].flags;
	const unsigned chunk = dma_modes[mode].chunk;
	dma_addr_t a = dma_map_single(n->dev, n->bounce, total, DMA_FROM_DEVICE);
	int ret = 0;
	u32 st;

	if (dma_mapping_error(n->dev, a)) return -ENOMEM;
	nw(n, NFC_CTL, (nr(n, NFC_CTL) | CTL_RAM_METHOD) & ~CTL_DMA_NORMAL);
	for (unsigned off = 0; off < total && !ret; off += chunk) {
		unsigned len = min_t(unsigned, chunk, total - off);

		n->desc->config = cpu_to_le32(DESC_FIRST | DESC_LAST);
		n->desc->size = cpu_to_le32(len);
		n->desc->buf = cpu_to_le32(a + off);
		n->desc->next = cpu_to_le32(n->desc_dma);
		nw(n, NFC_MDMA_STA, MDMA_DONE);                 /* clear */
		dma_wmb();
		nw(n, NFC_MDMA_DLBA, n->desc_dma);
		nw(n, NFC_CNT, len);
		ret = nfc_send(n, CMD_DATA_TRANS | flags);
		if (!ret)
			ret = readl_poll_timeout_atomic(n->base + NFC_MDMA_STA, st, st & MDMA_DONE, 1, CMD_TIMEOUT_US);
	}
	nw(n, NFC_CTL, nr(n, NFC_CTL) & ~CTL_RAM_METHOD);
	if (ret) nfc_ctl_reset(n);                               /* stop the engine before the buffer is unmapped */
	dma_unmap_single(n->dev, a, total, DMA_FROM_DEVICE);
	if (!ret) memcpy(out, n->bounce, total);
	return ret;
}

/* one raw page, len bytes (2112 for the stock layout, 2176 for the whole page) straight from the chip */
static int nfc_read_page_len(struct thea_nfc *n, uint32_t row, uint8_t *out, unsigned total)
{
	int ret = nfc_send(n, CMD_SEND_CMD1 | 0x00);
	if (ret) goto fail;
	nw(n, NFC_ADDR_LO, row << 16);          /* column 0 in the low half, row bits 15:0 in the high half */
	nw(n, NFC_ADDR_HI, row >> 16);
	ret = nfc_send(n, CMD_SEND_ADR | CMD_ADR_NUM(5));
	if (ret) goto fail;
	ret = nfc_send(n, CMD_SEND_CMD1 | CMD_WAIT_FLAG | 0x30);
	if (ret) goto fail;
	if (n->dma_mode >= 0) {
		ret = nfc_dma_in(n, out, total, n->dma_mode);
		if (ret) goto fail;
		return 0;
	}
	for (unsigned off = 0; off < total; off += 1024) {
		unsigned len = min_t(unsigned, 1024, total - off);
		nw(n, NFC_CNT, len);
		ret = nfc_send(n, CMD_DATA_TRANS);
		if (ret) goto fail;
		nfc_copy_out(n, out + off, len);
	}
	return 0;
fail:
	dev_err_ratelimited(n->dev, "page %u: controller timeout (ST=0x%08x), resetting it\n", row, nr(n, NFC_ST));
	nfc_ctl_reset(n);
	return ret;
}

/* Use DMA only in a mode that gives the same bytes as programmed I/O on the blocks around the root image header. */
static void nfc_dma_probe(struct thea_nfc *n)
{
	u8 *pio = kmalloc(THEA_RAW176, GFP_KERNEL), *got = kmalloc(THEA_RAW176, GFP_KERNEL);

	n->bounce = devm_kmalloc(n->dev, THEA_RAW176, GFP_KERNEL);
	if (!pio || !got || !n->bounce || dma_set_mask_and_coherent(n->dev, DMA_BIT_MASK(32))) goto out;
	n->desc = dmam_alloc_coherent(n->dev, sizeof *n->desc, &n->desc_dma, GFP_KERNEL);
	if (!n->desc) goto out;

	for (int mode = 0; mode < ARRAY_SIZE(dma_modes); mode++) {
		int ret = 0, i;

		for (i = 0; i < 64 && !ret; i++) {
			u32 pg = 242 * 64 + i * 61;                     /* every page position, over several blocks */
			ret = nfc_read_page_len(n, pg, pio, THEA_RAW176);
			if (ret) break;
			memset(got, 0xa5, THEA_RAW176);
			memset(n->bounce, 0xa5, THEA_RAW176);
			n->dma_mode = mode;
			ret = nfc_read_page_len(n, pg, got, THEA_RAW176);
			n->dma_mode = -1;
			if (!ret && memcmp(pio, got, THEA_RAW176)) ret = -EBADMSG;
		}
		if (!ret) {
			n->dma_mode = mode;
			dev_info(n->dev, "DMA reads on (mode %d): 64 pages identical to programmed I/O\n", mode);
			goto out;
		}
		dev_info(n->dev, "DMA mode %d failed at test page %d (%d): %*ph / %*ph\n", mode, i, ret, 8, got, 8, pio);
		nfc_ctl_reset(n);
	}
	dev_warn(n->dev, "no working DMA mode, staying with programmed I/O\n");
out:
	kfree(pio);
	kfree(got);
}

static int nfc_read_page(void *ctx, uint32_t row, uint8_t *out)
{
	return nfc_read_page_len(ctx, row, out, THEA_RAW_SIZE);
}

/* the fresh layout reads the whole 2176-byte page, once: the two BCH codewords correct what a vote would */
static int thea_nfc_read176(void *ctx, uint32_t pg, uint8_t *raw)
{
	struct thea_nfc *n = ctx;
	int ret;
	mutex_lock(&n->lock);
	ret = nfc_read_page_len(n, pg, raw, THEA_RAW176);
	mutex_unlock(&n->lock);
	return ret ? -EIO : 0;
}

/* the page source handed to the library: one page with the vote, serialized against the debugfs reader */
static int thea_nfc_read(void *ctx, uint32_t pg, uint8_t *raw)
{
	struct thea_nfc *n = ctx;
	int ret;
	mutex_lock(&n->lock);
	ret = thea_vote_read(&n->vote, nfc_read_page, n, pg, raw);
	mutex_unlock(&n->lock);
	return ret ? -EIO : 0;
}

/* Same read, but at the slower read_retry_clk_hz: the FTL calls this to retry a page that would not decode at the
 * normal clock. The clock is lowered and restored under the lock, so no other access runs at the slow rate. */
static int thea_nfc_read_slow(void *ctx, uint32_t pg, uint8_t *raw)
{
	struct thea_nfc *n = ctx;
	int ret;
	mutex_lock(&n->lock);
	clk_set_rate(n->mod, read_retry_clk_hz);
	ret = thea_vote_read(&n->vote, nfc_read_page, n, pg, raw);
	clk_set_rate(n->mod, clk_hz);
	mutex_unlock(&n->lock);
	return ret ? -EIO : 0;
}

/* debugfs (root only): "page" selects a physical page (write its number), reading it returns the 2112 raw bytes
 * (with the vote, like the block path); "stats" shows the vote counters. Used to compare against thea-nfc on the board. */
static ssize_t dbg_page_read(struct file *f, char __user *ubuf, size_t len, loff_t *pos)
{
	struct thea_nfc *n = f->private_data;
	u8 *raw = kmalloc(THEA_RAW_SIZE, GFP_KERNEL);
	ssize_t ret;
	if (!raw) return -ENOMEM;
	ret = thea_nfc_read(n, n->dbg_page, raw);
	if (!ret) ret = simple_read_from_buffer(ubuf, len, pos, raw, THEA_RAW_SIZE);
	kfree(raw);
	return ret;
}

static ssize_t dbg_page_write(struct file *f, const char __user *ubuf, size_t len, loff_t *pos)
{
	struct thea_nfc *n = f->private_data;
	u32 pg;
	int ret = kstrtou32_from_user(ubuf, len, 0, &pg);
	if (ret) return ret;
	if (pg >= THEA_PAGES) return -EINVAL;
	n->dbg_page = pg;
	return len;
}

static const struct file_operations dbg_page_fops = {
	.owner = THIS_MODULE, .open = simple_open, .read = dbg_page_read, .write = dbg_page_write, .llseek = default_llseek,
};

/* "raw176": the whole chip as whole pages, 2176 bytes each, one read of each and no vote; read it with dd bs=2176 */
static ssize_t dbg_raw_read(struct file *f, char __user *ubuf, size_t len, loff_t *pos)
{
	struct thea_nfc *n = f->private_data;
	u32 off, pg;
	u8 *raw;
	int ret;

	if (*pos < 0 || *pos >= (loff_t)THEA_PAGES * THEA_RAW176) return 0;
	pg = div_u64_rem(*pos, THEA_RAW176, &off);
	raw = kmalloc(THEA_RAW176, GFP_KERNEL);
	if (!raw) return -ENOMEM;
	ret = thea_nfc_read176(n, pg, raw);
	if (!ret) {
		len = min_t(size_t, len, THEA_RAW176 - off);
		if (copy_to_user(ubuf, raw + off, len)) ret = -EFAULT;
		else { *pos += len; ret = len; }
	}
	kfree(raw);
	return ret;
}

static const struct file_operations dbg_raw_fops = {
	.owner = THIS_MODULE, .open = simple_open, .read = dbg_raw_read, .llseek = default_llseek,
};

#if IS_ENABLED(CONFIG_MTD)
/*
 * "update176": one write() of exactly one block (64 pages of 2176 bytes) at a block-aligned offset erases that block and
 * programs it (pages that are all 0xFF are left unprogrammed, so they can still be written later); a buffer of all 0xFF
 * only erases. Blocks outside the boot area are refused, and all of them unless the
 * "update" parameter is on. The caller reads the block back through raw176.
 */
static ssize_t dbg_update_write(struct file *f, const char __user *ubuf, size_t len, loff_t *pos)
{
	const size_t block_raw = THEA_PAGES_PER_BLOCK * THEA_RAW176;
	struct thea_nfc *n = f->private_data;
	u32 off, block;
	u8 *buf;
	int ret;

	if (*pos < 0 || *pos >= (loff_t)THEA_PAGES * THEA_RAW176 || len != block_raw) return -EINVAL;
	block = div_u64_rem(*pos, block_raw, &off);
	if (off) return -EINVAL;
	if (!install && !(update && block >= THEA_BOOT_FIRST && block < THEA_BOOT_END) &&
	    !(pkg && block >= THEA_PKG_FIRST && block < THEA_PKG_END) && !(chain && THEA_CHAIN(block)) &&
	    !(retest && block == retest)) return -EPERM;
	buf = vmemdup_user(ubuf, len);
	if (IS_ERR(buf)) return PTR_ERR(buf);
	ret = thea_nfc_erase(n, block);
	if (!ret && memchr_inv(buf, 0xff, len))
		for (unsigned p = 0; p < THEA_PAGES_PER_BLOCK && !ret; p++)
			if (memchr_inv(buf + p * THEA_RAW176, 0xff, THEA_RAW176))
				ret = thea_nfc_program(n, block * THEA_PAGES_PER_BLOCK + p, buf + p * THEA_RAW176);
	kvfree(buf);
	if (ret) return ret;
	*pos += len;
	return len;
}

static const struct file_operations dbg_update_fops = {
	.owner = THIS_MODULE, .open = simple_open, .write = dbg_update_write, .llseek = default_llseek,
};
#endif

static int dbg_stats_show(struct seq_file *m, void *unused)
{
	struct thea_nfc *n = m->private;
	mutex_lock(&n->lock);
	seq_printf(m, "votes %u\npages %llu\nraw_reads %llu\nmismatches %llu\nno_majority %llu\n", votes,
		   (unsigned long long)n->vote.pages, (unsigned long long)n->vote.raw_reads,
		   (unsigned long long)n->vote.mismatches, (unsigned long long)n->vote.no_majority);
	mutex_unlock(&n->lock);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(dbg_stats);

/* "id": the chip's eight READ ID bytes as hex, so the backup tool can record which flash this machine has. */
static int dbg_id_show(struct seq_file *m, void *unused)
{
	struct thea_nfc *n = m->private;
	seq_printf(m, "%02x %02x %02x %02x %02x %02x %02x %02x\n",
		   n->id[0], n->id[1], n->id[2], n->id[3], n->id[4], n->id[5], n->id[6], n->id[7]);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(dbg_id);

/* "geometry": the page/block layout the driver is using, and whether it came from the chip's ONFI parameter page.
 * Anyone bringing up a different (pin-compatible) chip reads this to see what the chip reports. */
static int dbg_geom_show(struct seq_file *m, void *unused)
{
	struct thea_nfc *n = m->private;
	seq_printf(m, "page_bytes %u\nspare_bytes %u\nraw_page %u\npages_per_block %u\nblocks %u\nsource %s\n",
		   n->geom.page_bytes, n->geom.spare_bytes, n->geom.page_bytes + n->geom.spare_bytes,
		   n->geom.pages_per_block, n->geom.blocks, n->geom.onfi ? "onfi" : "built-in");
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(dbg_geom);

/* "read_clk_hz": the module clock used for reading. The backup tool lowers it to re-read a page that will not
 * decode (a read-retry: marginal cells read truer when clocked slower), then restores it. This only changes the
 * read clock; program and erase set write_clk_hz themselves in nfc_change(). Reading is otherwise side-effect-free. */
static ssize_t dbg_rclk_read(struct file *f, char __user *ubuf, size_t len, loff_t *pos)
{
	struct thea_nfc *n = f->private_data;
	char buf[24];
	int l;
	mutex_lock(&n->lock);
	l = scnprintf(buf, sizeof buf, "%lu\n", clk_get_rate(n->mod));
	mutex_unlock(&n->lock);
	return simple_read_from_buffer(ubuf, len, pos, buf, l);
}

static ssize_t dbg_rclk_write(struct file *f, const char __user *ubuf, size_t len, loff_t *pos)
{
	struct thea_nfc *n = f->private_data;
	unsigned long hz;
	int ret = kstrtoul_from_user(ubuf, len, 0, &hz);

	if (ret) return ret;
	mutex_lock(&n->lock);
	ret = clk_set_rate(n->mod, hz);
	mutex_unlock(&n->lock);
	if (ret) dev_err(n->dev, "could not set the read clock to %lu Hz: %d\n", hz, ret);
	return ret ? ret : (ssize_t)len;
}

static const struct file_operations dbg_rclk_fops = {
	.owner = THIS_MODULE, .open = simple_open, .read = dbg_rclk_read, .write = dbg_rclk_write, .llseek = default_llseek,
};

static int thea_nfc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	static const u8 want[5] = { 0x98, 0xDC, 0x91, 0x15, 0x76 };
	struct thea_nfc *n;
	u8 id[8];
	int ret;

	n = devm_kzalloc(dev, sizeof *n, GFP_KERNEL);
	if (!n) return -ENOMEM;
	n->dev = dev;
	mutex_init(&n->lock);
	n->dma_mode = -1;
	n->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(n->base)) return PTR_ERR(n->base);

	n->ahb = devm_clk_get(dev, "ahb");
	n->mod = devm_clk_get(dev, "mod");
	n->mbus = devm_clk_get(dev, "mbus");
	n->rst = devm_reset_control_get_exclusive(dev, "ahb");
	if (IS_ERR(n->ahb) || IS_ERR(n->mod) || IS_ERR(n->mbus) || IS_ERR(n->rst))
		return dev_err_probe(dev, IS_ERR(n->ahb) ? PTR_ERR(n->ahb) : IS_ERR(n->mod) ? PTR_ERR(n->mod) :
				     IS_ERR(n->mbus) ? PTR_ERR(n->mbus) : PTR_ERR(n->rst), "clocks or reset\n");

	/* same order as the userspace tool: bus gate and reset, MBUS gate, module clock with its rate, then the controller */
	ret = clk_prepare_enable(n->mbus);
	if (ret) return ret;
	ret = reset_control_deassert(n->rst);
	if (ret) goto off_mbus;
	ret = clk_prepare_enable(n->ahb);
	if (ret) goto off_rst;
	ret = clk_set_rate(n->mod, clk_hz);
	if (ret) { dev_err(dev, "cannot set the module clock to %lu Hz: %d\n", clk_hz, ret); goto off_ahb; }
	ret = clk_prepare_enable(n->mod);
	if (ret) goto off_ahb;
	dev_info(dev, "module clock %lu Hz\n", clk_get_rate(n->mod));

	nfc_ctl_reset(n);
	ret = nfc_read_id(n, id);
	if (ret) { dev_err(dev, "no answer to READ ID (%d)\n", ret); goto off_all; }
	memcpy(n->id, id, sizeof n->id);
	dev_info(dev, "NAND ID %02x %02x %02x %02x %02x\n", id[0], id[1], id[2], id[3], id[4]);

	/* Geometry. The built-in one is this chip's; always try ONFI so the "geometry" file is right (and to confirm a
	 * second-source chip of the same layout). ONFI is best-effort: if it does not answer, the built-in geometry stays. */
	n->geom.page_bytes = THEA_DATA_SIZE;                      /* 2048 */
	n->geom.spare_bytes = THEA_RAW176 - THEA_DATA_SIZE;       /* 128: the real spare, both codewords */
	n->geom.pages_per_block = THEA_PAGES_PER_BLOCK;           /* 64 */
	n->geom.blocks = THEA_BLOCKS;                             /* 4096 */
	{
		struct thea_geom g = {0};
		bool known = !memcmp(id, want, sizeof want);
		if (nfc_read_onfi(n, &g)) {
			dev_info(dev, "ONFI geometry: %u-byte page + %u spare (%u raw), %u pages/block, %u blocks\n",
				 g.page_bytes, g.spare_bytes, g.page_bytes + g.spare_bytes, g.pages_per_block, g.blocks);
			/* For the known part the data path uses the compile-time framing, so keep the built-in geometry as
			 * what we report unless ONFI agrees (then adopt it, which only sets source=onfi). An unknown part has
			 * nothing else, so take ONFI and let the gate below decide whether that geometry is safe to use. */
			if (!known || (g.page_bytes + g.spare_bytes == THEA_RAW176 && g.pages_per_block == THEA_PAGES_PER_BLOCK))
				n->geom = g;
			else
				dev_warn(dev, "ONFI geometry differs from the built-in one; keeping built-in for the known part\n");
		} else {
			dev_info(dev, "no ONFI parameter page; using the built-in geometry (2048+128, 64, 4096)\n");
		}
	}

	if (memcmp(id, want, sizeof want)) {
		/* The THEA1200 is heavily cost-reduced and the populated flash is not guaranteed to be one part; do not
		 * hard-wire a single chip. The ID is always logged and written into the backup's .details. A different
		 * chip can only be read safely if its page framing matches this build (the FTL/ECC and the raw page size
		 * are compile-time and specific to the known part). So an unknown chip is allowed only with the override
		 * AND only when ONFI confirms the same geometry (the usual second-source case); a different geometry is
		 * refused rather than read at the wrong raster. Runtime geometry for other page sizes is a later step. */
		u32 raw = n->geom.page_bytes + n->geom.spare_bytes;
		if (!allow_unknown_nand) {
			dev_err(dev, "unexpected NAND ID (known is 98 dc 91 15 76); refusing. Set allow_unknown_nand=1 to read a same-geometry chip anyway\n");
			ret = -ENODEV;
			goto off_all;
		}
		if (!n->geom.onfi) {
			dev_err(dev, "unknown NAND and no ONFI parameter page: cannot confirm the geometry; refusing\n");
			ret = -ENODEV;
			goto off_all;
		}
		if (raw != THEA_RAW176 || n->geom.pages_per_block != THEA_PAGES_PER_BLOCK || n->geom.blocks > THEA_BLOCKS) {
			dev_err(dev, "unknown NAND geometry (%u raw, %u pages/block, %u blocks) differs from this build (%u/%u/%u); a raw backup needs a matching build. Refusing\n",
				raw, n->geom.pages_per_block, n->geom.blocks, THEA_RAW176, THEA_PAGES_PER_BLOCK, THEA_BLOCKS);
			ret = -ENODEV;
			goto off_all;
		}
		dev_warn(dev, "unknown NAND ID but the same geometry as the known part; continuing for raw operations (allow_unknown_nand=1)\n");
	}
	dev_info(dev, "NAND status 0x%02x\n", nfc_read_status(n));
	ret = thea_vote_init(&n->vote, votes);
	if (ret) goto off_all;
	if (dma) nfc_dma_probe(n);

	n->dbg = debugfs_create_dir("thea_nand", NULL);
	debugfs_create_file("page", 0600, n->dbg, n, &dbg_page_fops);
	debugfs_create_file("stats", 0400, n->dbg, n, &dbg_stats_fops);
	debugfs_create_file("raw176", 0400, n->dbg, n, &dbg_raw_fops);
	debugfs_create_file("id", 0400, n->dbg, n, &dbg_id_fops);
	debugfs_create_file("geometry", 0400, n->dbg, n, &dbg_geom_fops);
	debugfs_create_file("read_clk_hz", 0600, n->dbg, n, &dbg_rclk_fops);
#if IS_ENABLED(CONFIG_MTD)
	debugfs_create_file("update176", 0200, n->dbg, n, &dbg_update_fops);
#endif

	platform_set_drvdata(pdev, n);
	ret = thea_fresh_none() ? 0 : thea_fresh_wanted() ? thea_fresh_attach(thea_nfc_read176, n) : thea_blk_attach(thea_nfc_read, read_retry_clk_hz ? thea_nfc_read_slow : NULL, n);
	if (ret) goto off_dbg;
#if IS_ENABLED(CONFIG_MTD)
	if (mtd) {
		static const struct thea_chip_ops ops = { .read = thea_nfc_read176, .program = thea_nfc_program, .erase = thea_nfc_erase };
		struct thea_mtd_config cfg = {
			.first = mtd_first, .nblocks = mtd_nblocks, .write = false,
			.bad = known_bad, .nbad = known_bad_count, .forget = bbt_forget,
		};
		if (write) {
			int st = nfc_read_status(n);

			if (mtd_first < THEA_WRITE_FLOOR || mtd_first >= THEA_BLOCKS || !mtd_nblocks ||
			    mtd_nblocks > THEA_BLOCKS - THEA_MTD_BBT_BLOCKS - mtd_first) {
				dev_err(dev, "write=1 refused: mtd_first %u, mtd_nblocks %u\n", mtd_first, mtd_nblocks);
			} else if (st < 0 || !(st & STATUS_WP_OFF)) {
				dev_err(dev, "write=1 refused: the chip is write protected or does not answer (%d)\n", st);
			} else {
				cfg.write = true;
				n->wr_first = mtd_first;
				n->wr_count = mtd_nblocks + THEA_MTD_BBT_BLOCKS;
				dev_warn(dev, "writing enabled for blocks %u..%u, at %lu Hz\n", n->wr_first,
					 n->wr_first + n->wr_count - 1, write_clk_hz);
			}
		}
		ret = thea_mtd_attach(&ops, n, &cfg);
		if (ret) dev_err(dev, "no MTD device (%d)\n", ret);        /* the disks stay */
	}
#endif
	return 0;

off_dbg:
	debugfs_remove_recursive(n->dbg);
	thea_vote_free(&n->vote);
off_all:
	clk_disable_unprepare(n->mod);
off_ahb:
	clk_disable_unprepare(n->ahb);
off_rst:
	reset_control_assert(n->rst);
off_mbus:
	clk_disable_unprepare(n->mbus);
	return ret;
}

static void thea_nfc_remove(struct platform_device *pdev)
{
	struct thea_nfc *n = platform_get_drvdata(pdev);
	/* the disks go first (no I/O may be in flight), then the debugfs reader, then the clocks */
#if IS_ENABLED(CONFIG_MTD)
	WARN_ON(thea_mtd_detach());
#endif
	thea_blk_detach();
	thea_fresh_detach();
	debugfs_remove_recursive(n->dbg);
	thea_vote_free(&n->vote);
	clk_disable_unprepare(n->mod);
	clk_disable_unprepare(n->ahb);
	reset_control_assert(n->rst);
	clk_disable_unprepare(n->mbus);
}

static const struct of_device_id thea_nfc_of_match[] = {
	{ .compatible = "retrogames,thea1200-nand" },
	{ }
};
MODULE_DEVICE_TABLE(of, thea_nfc_of_match);

struct platform_driver thea_nfc_driver = {
	.probe = thea_nfc_probe,
	.remove = thea_nfc_remove,
	.driver = { .name = "thea-nand", .of_match_table = thea_nfc_of_match },
};
