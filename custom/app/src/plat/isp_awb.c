/*
 * Automatic white balance on top of our own ISP.
 *
 * The statistics are taken BEFORE the balance: changing the gains does not alter them (checked on
 * the camera). So the required gains are computed directly from the measurement, and smoothness
 * is needed only for the eye and against jitter.
 *
 * The average over the whole frame won't do: a red object filling half the frame would pull
 * the balance to turquoise. We take only cells that look grey and use
 * their median, not the mean.
 *
 * What counts as grey. The warmer the light, the larger R/G and the smaller B/G, while their
 * product hardly changes. Measured on cv2003 against a grey wall: 0.49 and
 * 0.57 (product 0.28) under one lamp, 0.70 and 0.46 (0.32) under another,
 * warm one. Hence the corridor below; saturated red (R/G = 1.7) does not fall into it.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "isp_awb.h"
#include "isp_core.h"
#include "isp_stat.h"

#define REG_WB_LO	0x570u	/* R | G << 16; in a rotated frame B | G << 16 */
#define REG_WB_HI	0x574u	/* G | B << 16; in a rotated frame G | R << 16 */
#define GAIN_ONE	512u

/* Channel ratios are in units of 1/1024. */
#define Q		1024u
#define R_MIN		(Q * 35 / 100)
#define R_MAX		(Q * 110 / 100)
#define B_MIN		(Q * 22 / 100)
#define B_MAX		(Q * 90 / 100)
#define PROD_MIN	(Q * 20 / 100)
#define PROD_MAX	(Q * 42 / 100)

/* Darker is noise and black residue; lighter, a channel may have hit the ceiling. */
#define G_MIN		5u
#define G_MAX		700u

/* Too few grey cells — keep the previous gains. */
#define CELLS_MIN	24u

/* A step covers a quarter of the way; less than 2% we leave alone. */
#define STEP_DIV	4
#define DEAD_PCT	2

static unsigned cur_r, cur_b;
static int moving;	/* moving to the target; otherwise wait until it leaves the band */

static int cmp_u32(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;

	return x < y ? -1 : x > y;
}

void isp_awb_init(void)
{
	unsigned first = isp_core_read(REG_WB_LO) & 0xffffu;
	unsigned last = isp_core_read(REG_WB_HI) >> 16;

	cur_r = isp_core_blue_first() ? last : first;
	cur_b = isp_core_blue_first() ? first : last;
	moving = 1;
}

void isp_awb_get(struct isp_awb_info *info)
{
	info->r_gain = cur_r;
	info->b_gain = cur_b;
	info->cells = 0;
}

void isp_awb_reapply(void)
{
	isp_core_write(REG_WB_LO, (isp_core_blue_first() ? cur_b : cur_r) | GAIN_ONE << 16);
	isp_core_write(REG_WB_HI, GAIN_ONE | (isp_core_blue_first() ? cur_r : cur_b) << 16);
}

static unsigned approach(unsigned cur, unsigned want)
{
	int d = ((int)want - (int)cur) / STEP_DIV;

	return d ? (unsigned)((int)cur + d) : want;
}

static int off_target(unsigned cur, unsigned want, unsigned pct)
{
	return (unsigned)abs((int)want - (int)cur) * 100u > want * pct;
}

int isp_awb_step(struct isp_awb_info *info)
{
	static struct isp_stat st;
	static uint32_t rs[STAT_CELLS], bs[STAT_CELLS];
	unsigned i, n = 0, want_r, want_b;

	if (isp_stat_read(&st) < 0)
		return -1;

	for (i = 0; i < STAT_CELLS; i++) {
		uint32_t g = (st.sum[STAT_G1][i] + st.sum[STAT_G2][i]) / 2;
		uint32_t r, b, p;

		if (g < G_MIN * STAT_CELL_PX || g > G_MAX * STAT_CELL_PX)
			continue;
		r = (uint32_t)((uint64_t)st.sum[STAT_R][i] * Q / g);
		b = (uint32_t)((uint64_t)st.sum[STAT_B][i] * Q / g);
		if (r < R_MIN || r > R_MAX || b < B_MIN || b > B_MAX)
			continue;
		p = r * b / Q;
		if (p < PROD_MIN || p > PROD_MAX)
			continue;
		rs[n] = r;
		bs[n] = b;
		n++;
	}

	if (info) {
		info->r_gain = cur_r;
		info->b_gain = cur_b;
		info->cells = n;
	}
	if (n < CELLS_MIN)
		return -1;

	qsort(rs, n, sizeof(rs[0]), cmp_u32);
	qsort(bs, n, sizeof(bs[0]), cmp_u32);
	want_r = GAIN_ONE * Q / rs[n / 2];
	want_b = GAIN_ONE * Q / bs[n / 2];

	/* Once moving, we get to within 2%; after that we start again only on
	 * a deviation twice as large, otherwise the tint would breathe with measurement noise. */
	{
		unsigned pct = moving ? DEAD_PCT : DEAD_PCT * 2;

		moving = off_target(cur_r, want_r, pct) ||
			 off_target(cur_b, want_b, pct);
	}
	if (!moving)
		return 0;

	cur_r = approach(cur_r, want_r);
	cur_b = approach(cur_b, want_b);
	isp_awb_reapply();

	if (info) {
		info->r_gain = cur_r;
		info->b_gain = cur_b;
	}
	return 1;
}
