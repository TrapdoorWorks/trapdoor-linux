/* SPDX-License-Identifier: Dual MIT/GPL */
/*
 * Page program and block erase for the H6 NAND controller. THIS IS THE ONLY CODE IN THE MODULE THAT CAN CHANGE THE CHIP.
 *
 * Included by thea_nfc.c, and by write_test.c which runs it against a simulated controller. The command sequences are
 * those of docs/nand/tools/thea-nfw.c, which has written this chip: ECC and randomizer off, pages go out as given.
 *
 * Its own limits, independent of the MTD layer above. Two windows, both closed unless switched on:
 *   - data: n->wr_first .. n->wr_first + n->wr_count (module has write=1), never below THEA_WRITE_FLOOR
 *   - boot area: THEA_BOOT_FIRST .. THEA_BOOT_END - 1, only while the "update" parameter is on (thea-update)
 *   - everything, only with the "install" parameter (the installer ramdisk)
 *   - nothing is sent for a block in the "bad" list, and a block that carries a bad mark is never erased
 *   - writes run at write_clk_hz, the reader's clock is restored afterwards
 *
 * Needs from the includer: struct thea_nfc (lock, mod, dev, wr_first, wr_count), nw(), nfc_send(), nfc_read_status(),
 * nfc_ctl_reset(), clk_hz, write_clk_hz, update, install, known_bad[], known_bad_count, retest, thea_nfc_read176().
 */
#define THEA_WRITE_FLOOR 512u
#define THEA_BOOT_FIRST  64u
#define THEA_BOOT_END    480u            /* our U-Boot starts here */
#define THEA_PKG_FIRST   8u              /* our copy of the boot package (boot loader); the copies from 18 on stay stock */
#define THEA_PKG_END     18u
#define THEA_UBOOT_FIRST 480u            /* our U-Boot for our own boot0: 480 and its spare copy at 496 */
#define THEA_UBOOT_END   512u
/* our own boot chain: block 0 (boot0; the vendor copies in blocks 1..7 are never opened) and the U-Boot blocks */
#define THEA_CHAIN(b)    ((b) == 0 || ((b) >= THEA_UBOOT_FIRST && (b) < THEA_UBOOT_END))

#define CMD_ACCESS_DIR BIT(20)           /* data goes from the controller RAM to the chip */
#define STATUS_FAIL    0x01              /* the last program or erase failed */
#define STATUS_READY   0x40
#define STATUS_WP_OFF  0x80              /* clear: write protected */

static bool nfc_may_write(struct thea_nfc *n, u32 block)
{
	/* the one exception to known_bad: the block a person is testing, and only if it is on that list */
	if (retest && block == retest && block >= THEA_WRITE_FLOOR)
		for (unsigned i = 0; i < known_bad_count; i++)
			if (known_bad[i] == block) return true;
	if (!install && !(update && block >= THEA_BOOT_FIRST && block < THEA_BOOT_END) &&
	    !(pkg && block >= THEA_PKG_FIRST && block < THEA_PKG_END) && !(chain && THEA_CHAIN(block))) {
		if (block < THEA_WRITE_FLOOR || block >= THEA_BLOCKS) return false;
		if (block < n->wr_first || block - n->wr_first >= n->wr_count) return false;
	}
	for (unsigned i = 0; i < known_bad_count; i++)
		if (known_bad[i] == block) return false;
	return true;
}

/* wait for the chip after a program or erase and say whether it worked */
static int nfc_finish_write(struct thea_nfc *n)
{
	for (int i = 0; i < 1000; i++) {
		int st = nfc_read_status(n);

		if (st < 0) return st;
		if (st & STATUS_READY) return (st & STATUS_WP_OFF) && !(st & STATUS_FAIL) ? 0 : -EIO;
		usleep_range(50, 100);
	}
	return -ETIMEDOUT;
}

/* stop a sequence that was cut off half way, in the controller and in the chip */
static void nfc_abort_write(struct thea_nfc *n)
{
	nfc_ctl_reset(n);
	nfc_send(n, CMD_SEND_CMD1 | CMD_WAIT_FLAG | 0xFF);
}

static int nfc_program_seq(struct thea_nfc *n, u32 row, const u8 *raw)
{
	int ret = nfc_send(n, CMD_SEND_CMD1 | 0x80);

	if (ret) return ret;
	nw(n, NFC_ADDR_LO, row << 16);
	nw(n, NFC_ADDR_HI, row >> 16);
	ret = nfc_send(n, CMD_SEND_ADR | CMD_ADR_NUM(5));
	for (unsigned off = 0; off < THEA_RAW176 && !ret; off += 1024) {
		unsigned len = min_t(unsigned, 1024, THEA_RAW176 - off);

		for (unsigned i = 0; i < len; i += 4)
			nw(n, NFC_RAM0 + i, get_unaligned_le32(raw + off + i));
		nw(n, NFC_CNT, len);
		ret = nfc_send(n, CMD_DATA_TRANS | CMD_ACCESS_DIR);
	}
	if (!ret) ret = nfc_send(n, CMD_SEND_CMD1 | CMD_WAIT_FLAG | 0x10);
	return ret;
}

static int nfc_erase_seq(struct thea_nfc *n, u32 block)
{
	int ret = nfc_send(n, CMD_SEND_CMD1 | 0x60);

	if (ret) return ret;
	nw(n, NFC_ADDR_LO, block * THEA_PAGES_PER_BLOCK);        /* three row-address cycles, no column */
	ret = nfc_send(n, CMD_SEND_ADR | CMD_ADR_NUM(3));
	if (!ret) ret = nfc_send(n, CMD_SEND_CMD1 | CMD_WAIT_FLAG | 0xD0);
	return ret;
}

/* one program (raw != NULL: page pg) or erase (raw == NULL: block of page pg), with the lock and the slow clock */
static int nfc_change(struct thea_nfc *n, u32 pg, const u8 *raw)
{
	const u32 block = pg / THEA_PAGES_PER_BLOCK;
	int ret;

	mutex_lock(&n->lock);
	if (!nfc_may_write(n, block)) {
		dev_err(n->dev, "refused to %s block %u: outside the writable window\n", raw ? "program" : "erase", block);
		ret = -EPERM;
		goto out;
	}
	ret = clk_set_rate(n->mod, write_clk_hz);
	if (ret) goto out;
	ret = raw ? nfc_program_seq(n, pg, raw) : nfc_erase_seq(n, block);
	if (ret) nfc_abort_write(n);
	else ret = nfc_finish_write(n);
	if (clk_set_rate(n->mod, clk_hz)) dev_err(n->dev, "could not restore the read clock\n");
	if (ret) dev_err(n->dev, "%s of block %u (page %u) failed: %d\n", raw ? "program" : "erase", block, pg, ret);
out:
	mutex_unlock(&n->lock);
	return ret ? -EIO : 0;
}

static int thea_nfc_program(void *ctx, u32 pg, const u8 raw[THEA_RAW176])
{
	return nfc_change(ctx, pg, raw);
}

/* erasing destroys the mark, so look first; a page that cannot be read counts as marked */
static bool nfc_marked(struct thea_nfc *n, u32 block)
{
	static const u8 pages[] = THEA_MARK_PAGES;
	u8 *raw = kmalloc(THEA_RAW176, GFP_KERNEL);
	bool marked = !raw;

	for (unsigned i = 0; !marked && i < ARRAY_SIZE(pages); i++)
		marked = thea_nfc_read176(n, block * THEA_PAGES_PER_BLOCK + pages[i], raw) || thea_page_marked(raw);
	kfree(raw);
	return marked;
}

static int thea_nfc_erase(void *ctx, u32 block)
{
	struct thea_nfc *n = ctx;

	if (block >= THEA_BLOCKS) return -EIO;          /* before the multiplication can wrap */
	if ((!retest || block != retest) && nfc_marked(n, block)) {
		dev_err(n->dev, "refused to erase block %u: it is marked bad\n", block);
		return -EIO;
	}
	return nfc_change(ctx, block * THEA_PAGES_PER_BLOCK, NULL);
}
