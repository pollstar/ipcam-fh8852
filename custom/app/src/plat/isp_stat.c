/*
 * Reading the ISP brightness statistics. Shared by auto exposure and white balance.
 */

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#include "isp_core.h"
#include "isp_stat.h"

/* Statistics buffer: register 0x0524 holds the physical address of the record that
 * the hardware is filling now. There are three records, in a ring, stride 0x60c8, so
 * the pointer has to be re-read before every measurement.
 *
 * The brightness grid lies at offset +0x2030 from it: 1024 blocks, FOUR
 * 32-bit words each:
 *     word0  sum of brightness over the block
 *     word1  number of pixels in the block (480)
 *     word2  minimum over the block
 *     word3  maximum over the block
 *
 * These are four 16x16 tables in a row, each covering the whole frame — the Bayer channels;
 * in order red, two green, blue (checked against objects), and in a
 * frame rotated by 180° — blue, two green, red.
 *
 * Previously the pointer's page was read here and the first thing that looked like the
 * start of a record was taken. There is no grid at +0x0000, so the tail of the NEIGHBOURING
 * record was found: a few dozen last blocks of the frame and garbage after them. Because
 * of this the measurement differed severalfold between runs on the same scene. */
#define REG_STAT_PTR	0x0524u
#define STAT_GRID_OFF	0x2030u
#define STAT_BYTES	(STAT_PLANES * STAT_CELLS * 16u)

/* More than the sensor bit depth — so the word holds not a sum but garbage. */
#define STAT_SUM_MAX	(4095u * STAT_CELL_PX)

/* Warn once: we read several times a second. */
static int fail(const char *what, uint32_t addr)
{
	static int said;

	if (!said++)
		fprintf(stderr, "stat: %s (0x%08x)\n", what, addr);
	return -1;
}

int isp_stat_read(struct isp_stat *st)
{
	static int memfd = -1;
	const volatile uint32_t *w;
	uint32_t ptr, addr, page;
	unsigned p, i;
	size_t len;
	void *m;
	int bad = 0;

	if (memfd < 0) {
		memfd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
		if (memfd < 0)
			return fail("/dev/mem не открыт", 0);
	}

	ptr = isp_core_read(REG_STAT_PTR);
	if (ptr == 0)
		return fail("указатель нулевой", 0);

	addr = ptr + STAT_GRID_OFF;
	page = addr & ~0xfffu;
	len = (addr - page) + STAT_BYTES;
	m = mmap(NULL, len, PROT_READ, MAP_SHARED, memfd, page);
	if (m == MAP_FAILED)
		return fail("mmap не прошёл", page);
	w = (const volatile uint32_t *)((const char *)m + (addr - page));

	for (p = 0; p < STAT_PLANES && !bad; p++) {
		uint32_t *dst = st->sum[isp_core_blue_first() ? STAT_PLANES - 1 - p : p];

		for (i = 0; i < STAT_CELLS; i++, w += 4) {
			uint32_t sum = w[0];

			if (w[1] != STAT_CELL_PX || sum > STAT_SUM_MAX) {
				bad = 1;
				break;
			}
			dst[i] = sum;
		}
	}
	munmap(m, len);

	/* An incomplete grid does not describe the whole frame — such a measurement is skipped. */
	return bad ? fail("сетка не готова", addr) : 0;
}
