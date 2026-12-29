/*
 * ispoke.c — read or write a single ISP register on a live stream.
 *
 * Why. A setting can't be checked by restarting the probe: it
 * initialises the whole ISP anew, and then it is unclear what had the effect — the new
 * register value or the reinitialisation itself. The technique that worked with
 * sensor registers (snsregs w ...) is needed for the ISP too: we change ONE register
 * of a working pipeline and look at the next frame right away.
 *
 * ispdump was deliberately left read-only, so that it can be run on top of
 * stock without fear. Writing lives here, separately.
 *
 * ATTENTION: write only to known ISP registers. Don't probe arbitrary
 * physical addresses — accessing a non-existent address
 * hangs the bus, and only a power cycle helps.
 *
 *   ispoke <offset>                   — read
 *   ispoke <offset> <value>           — write and read back
 *   ispoke <offset> <value> ...       — several pairs in one run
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

int main(int argc, char **argv)
{
	volatile uint8_t *regs;
	int fd, i, rc = 0;

	if (argc < 2) {
		fprintf(stderr,
			"ispoke <offset> [value] [<offset> <value> ...]\n"
			"  offset is from the start of the ISP registers, a multiple of 4, below 0x%x\n",
			ISP_REG_SIZE);
		return 2;
	}

	fd = open("/dev/mem", O_RDWR | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "ispoke: /dev/mem: %s\n", strerror(errno));
		return 1;
	}

	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ | PROT_WRITE,
		    MAP_SHARED, fd, ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "ispoke: mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	/* One argument — just a read. */
	if (argc == 2) {
		uint32_t off = (uint32_t)strtoul(argv[1], NULL, 0);
		if ((off & 3u) || off + 4u > ISP_REG_SIZE) {
			fprintf(stderr, "ispoke: offset 0x%x is out of range\n", off);
			rc = 2;
		} else {
			printf("  [0x%04x] = 0x%08x\n", off,
			       *(volatile uint32_t *)(regs + off));
		}
		goto out;
	}

	for (i = 1; i + 1 < argc; i += 2) {
		uint32_t off = (uint32_t)strtoul(argv[i], NULL, 0);
		uint32_t val = (uint32_t)strtoul(argv[i + 1], NULL, 0);
		uint32_t was, back;

		if ((off & 3u) || off + 4u > ISP_REG_SIZE) {
			fprintf(stderr, "ispoke: offset 0x%x is out of range\n", off);
			rc = 2;
			continue;
		}

		was = *(volatile uint32_t *)(regs + off);
		*(volatile uint32_t *)(regs + off) = val;
		back = *(volatile uint32_t *)(regs + off);

		printf("  [0x%04x] was 0x%08x <= 0x%08x  (reads back 0x%08x)%s\n",
		       off, was, val, back,
		       back == val ? "" : "  <- MISMATCH");
	}

out:
	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return rc;
}
