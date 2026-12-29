/* detectwatch — watching the ISP frame detection registers.
 *
 * Why. Comparing the working stock with our probe gave a single
 * substantial discrepancy:
 *
 *     field               stock         us
 *     ISP Resolution      1920x1080     1920x1080   <- matches
 *     Detect frame size   6348x1350     6349x0
 *     Detect input size   1920x1080     0x0
 *     Vi Overflow                 0     797
 *
 * WHERE THESE NUMBERS COME FROM
 *
 * Analysing v_seq_show showed the main thing: the height IS NOT READ READY-MADE
 * from anywhere, the driver COMPUTES it by division. Fields 0x2bc..0x2c6 in
 * the fh81_isp structure are a cache of the result, not the source:
 *
 *     [0x2bc] frame width  = isp_read(0x1460)
 *     [0x2be] frame height = isp_read(0x1464) / [0x2bc]
 *     [0x2c4] input width  = isp_read(0x1460)
 *     [0x2c6] input height = isp_read(0x1468) / [0x2c4]
 *     [0x2c8] ISP Resolution W = (isp_read(0x138) & 0xfff) + 1
 *
 * The division is guarded: a zero divisor is replaced with one. So a zero
 * height means one of two things — either a zero NUMERATOR (0x1464 or
 * 0x1468), or a quotient below one. This probe reads both the registers
 * themselves and repeats the division, to tell one from the other.
 *
 * Registers 0x1460/0x1464/0x1468 are HARDWARE counters: how many clocks in a
 * line and how many pixels arrived in total. Nobody sets them.
 *
 * A PAST MISTAKE, not to be repeated. At first this probe read
 * 0x2bc..0x2ca directly at 0xe8400000, taking structure offsets for
 * register offsets. The result was garbage: 9858x0 and 39771x39774. The fh81_isp
 * base is a driver structure in kernel memory, and the real registers
 * the driver takes from its field [0x28] via isp_read.
 *
 * A single read proves nothing: the sf heigh field in /proc/driver/mipi
 * flickers between 1080 and zero ON STOCK TOO, and I have already drawn a
 * wrong conclusion from this once. So we read many times in a row.
 *
 * Read only, safe on top of stock.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u

/* The real hardware registers, as v_seq_show reads them. */
#define R_LINE_TICKS 0x1460   /* clocks per line: the divisor of both heights */
#define R_FRAME_PIX  0x1464   /* total frame pixels WITH BLANKING */
#define R_INPUT_PIX  0x1468   /* total pixels of the active part */
#define R_RES        0x138    /* configured resolution: low 12 bits + 1 */

int main(int argc, char **argv)
{
	unsigned n = 20, delay_ms = 50;
	int fd;
	volatile unsigned char *regs;
	unsigned fh_nz = 0, ih_nz = 0, pix_nz = 0;

	if (argc > 1)
		n = (unsigned)strtoul(argv[1], NULL, 0);
	if (argc > 2)
		delay_ms = (unsigned)strtoul(argv[2], NULL, 0);

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		perror("open /dev/mem");
		return 1;
	}
	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ, MAP_SHARED, fd,
		    ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		perror("mmap");
		close(fd);
		return 1;
	}

#define RD32(off) (*(volatile unsigned int *)(regs + (off)))

	printf("  #   0x1460 (такты|активных)   0x1464 кадр   0x1468 вход"
	       "   -> строк кадра   строк входа\n");

	for (unsigned i = 0; i < n; i++) {
		unsigned ticks = RD32(R_LINE_TICKS);
		unsigned fpix  = RD32(R_FRAME_PIX);
		unsigned ipix  = RD32(R_INPUT_PIX);

		/* 0x1460 — TWO fields in one word; the bit widths were taken from
		 * a working stock, where it equals 125835468:
		 *   low 16 bits  — clocks per line           (6348)
		 *   high 16 bits — active pixels             (1920)
		 * The driver divides by the low half, so we take it as the divisor. */
		unsigned tk = ticks & 0xffff;
		unsigned act = ticks >> 16;
		unsigned div = tk ? tk : 1;
		unsigned fh = fpix / div;
		unsigned ih = ipix / div;

		if (fh)
			fh_nz++;
		if (ih)
			ih_nz++;
		if (ipix)
			pix_nz++;

		printf("%4u   %10u (%5u|%5u)   %10u   %10u   -> %6u   %6u\n",
		       i, ticks, tk, act, fpix, ipix, fh, ih);

		if (delay_ms)
			usleep(delay_ms * 1000);
	}

	printf("\nвысота кадра ненулевая: %u из %u\n", fh_nz, n);
	printf("высота входа ненулевая: %u из %u\n", ih_nz, n);
	printf("счётчик пикселей входа (0x1468) ненулевой: %u из %u\n",
	       pix_nz, n);
	printf("заданное разрешение (0x138): %u\n", (RD32(R_RES) & 0xfff) + 1);

	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return 0;
}
