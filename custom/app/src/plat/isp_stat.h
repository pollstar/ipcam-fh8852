/* ISP brightness statistics by Bayer channel. Details are in isp_stat.c. */
#ifndef ISP_STAT_H
#define ISP_STAT_H

#include <stdint.h>

#define STAT_CELLS	256u	/* 16x16 grid over the whole frame */
#define STAT_CELL_PX	480u	/* samples of a channel in a cell */

enum { STAT_R, STAT_G1, STAT_G2, STAT_B, STAT_PLANES };

struct isp_stat {
	/* Sums, not means: in shadows the mean is single units, and division
	 * would eat up the precision of the R/G and B/G ratios. */
	uint32_t sum[STAT_PLANES][STAT_CELLS];
};

/* 0 — read, -1 — statistics not ready. */
int isp_stat_read(struct isp_stat *st);

#endif
