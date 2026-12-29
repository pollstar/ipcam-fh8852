/*
 * ispdump.c — take a snapshot of the ISP registers as "offset value".
 *
 * Why. Comparing against a live stock is the fastest way to find a discrepancy:
 * this technique has found an error in one pass more than once. Via devmem, one
 * register at a time, that is hundreds of ssh calls, so we read with a single mapping
 * and print so that two snapshots can be compared with an ordinary diff.
 *
 * Configures and writes nothing: read only, safe to run
 * on top of a working stock.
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
/* Live area: the stock ISP does not read past 0xeb0 (checked over the whole image). */
#define ISP_LIVE_LIMIT 0xeb0u

int main(int argc, char **argv)
{
	uint32_t limit = ISP_LIVE_LIMIT;
	volatile uint8_t *regs;
	int fd;

	if (argc > 1 && !strcmp(argv[1], "--all"))
		limit = ISP_REG_SIZE;

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "ispdump: /dev/mem: %s\n", strerror(errno));
		return 1;
	}

	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ, MAP_SHARED, fd, ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "ispdump: mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	for (uint32_t off = 0; off + 4 <= limit; off += 4)
		printf("%04x %08x\n", off,
		       *(volatile uint32_t *)(regs + off));

	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return 0;
}
