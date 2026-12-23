/* bigfont: give a console a 16x32 PSF2 font (busybox loadfont only takes 8 pixel wide ones).
 * usage: bigfont <font.psf> [tty] */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/kd.h>

int main(int argc, char **argv)
{
	static uint8_t data[512 * 64];
	uint32_t h[8];                     /* magic, version, header size, flags, glyphs, bytes per glyph, height, width */
	FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
	if (!f || fread(h, 4, 8, f) != 8 || h[0] != 0x864ab572 || h[4] > 512 || h[5] != 64 || h[6] != 32 || h[7] != 16 ||
	    fseek(f, h[2], SEEK_SET) || fread(data, 64, h[4], f) != h[4]) {
		fprintf(stderr, "usage: bigfont <16x32 psf2 font> [tty]\n");
		return 1;
	}
	int fd = open(argc > 2 ? argv[2] : "/dev/tty1", O_RDWR | O_NOCTTY);
	struct console_font_op op = { .op = KD_FONT_OP_SET, .width = 16, .height = 32, .charcount = h[4], .data = data };
	/* KD_FONT_OP_SET wants 32 rows per glyph, which is what a 32 high font has */
	if (fd < 0 || ioctl(fd, KDFONTOP, &op)) { perror("bigfont"); return 1; }
	return 0;
}
