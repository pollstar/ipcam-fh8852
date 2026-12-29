/*
 * ispdetect.c — watch the ISP input image detection registers.
 *
 * Why. The /proc/driver/isp report prints the lines "Detect frame size" and
 * "Detect input size", but computes them RIGHT AT THE MOMENT OF READING from live
 * hardware registers. Analysis of v_seq_show (isp.ko 0x2b7c):
 *
 *   [0x1460]            -> half-word, divisor of lines
 *   [0x1464] >> 16      -> half-word, divisor of frames
 *   [0x1440+0x24]=0x1464 / divisor -> width  ("frame size")
 *   [0x1440+0x28]=0x1468 / divisor -> height
 *
 * That is, this is not a setting but a MEASUREMENT: how many clocks and lines the hardware
 * really counted at the input. A zero height means that the frame sync
 * signal does not reach the block.
 *
 * A single read via /proc is useless: by that time the probe has already
 * finished and the stream is stopped. So we read the registers ourselves, in a loop,
 * while the stream is running.
 *
 * Read only, configures nothing: safe to run on top of a
 * working probe or stock.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>

#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u

/* Input counter registers, named according to the analysis of v_seq_show. */
#define R_HCNT_DIV 0x1460u	/* divisor for lines (half-word)          */
#define R_VCNT_DIV 0x1464u	/* upper half-word — divisor for frames   */
#define R_HSIZE    0x1464u	/* the same word: measured width          */
#define R_VSIZE    0x1468u	/* measured height                        */

/* Neighbouring registers of the same block — to see the whole picture. */
static const uint32_t extra[] = {
	0x1440, 0x1444, 0x1448, 0x144c, 0x1450, 0x1454, 0x1458, 0x145c,
	0x1460, 0x1464, 0x1468, 0x146c, 0x1470, 0x1474,
};

int main(int argc, char **argv)
{
	unsigned rounds = 10, delay_ms = 300, i, n;
	volatile uint8_t *regs;
	int fd;

	if (argc > 1)
		rounds = (unsigned)strtoul(argv[1], NULL, 0);
	if (argc > 2)
		delay_ms = (unsigned)strtoul(argv[2], NULL, 0);

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "ispdetect: /dev/mem: %s\n", strerror(errno));
		return 1;
	}
	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ, MAP_SHARED, fd, ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "ispdetect: mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	printf("watching the input detection registers, %u samples every %u ms\n\n",
	       rounds, delay_ms);

	for (i = 0; i < rounds; i++) {
		uint32_t hdiv, vdiv, hsz, vsz, w, h;

		hdiv = *(volatile uint32_t *)(regs + R_HCNT_DIV) & 0xffffu;
		vdiv = *(volatile uint32_t *)(regs + R_VCNT_DIV) >> 16;
		hsz  = *(volatile uint32_t *)(regs + R_HSIZE);
		vsz  = *(volatile uint32_t *)(regs + R_VSIZE);

		/* The driver divides by 1 if the divisor is zero (0x2bec). */
		w = hsz / (hdiv ? hdiv : 1);
		h = vsz / (vdiv ? vdiv : 1);

		printf("sample %2u: detected %ux%u   (hdiv=%u vdiv=%u hsz=0x%08x vsz=0x%08x)\n",
		       i, w, h, hdiv, vdiv, hsz, vsz);

		printf("        ");
		for (n = 0; n < sizeof(extra) / sizeof(extra[0]); n++)
			printf("%04x=%08x%s", extra[n],
			       *(volatile uint32_t *)(regs + extra[n]),
			       (n % 5 == 4) ? "\n        " : " ");
		printf("\n");

		if (i + 1 < rounds)
			usleep(delay_ms * 1000);
	}

	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return 0;
}
