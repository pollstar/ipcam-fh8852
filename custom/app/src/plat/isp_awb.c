/*
 * Автоматический баланс белого поверх своего ISP.
 *
 * Статистика снимается ДО баланса: смена усилений её не меняет (проверено на
 * камере). Поэтому нужные усиления считаются прямо из замера, а плавность
 * нужна только глазу и против дрожания.
 *
 * Среднее по всему кадру не годится: красный предмет в полкадра увёл бы
 * баланс в бирюзовый. Берём только ячейки, похожие на серое, и по ним —
 * медиану, а не среднее.
 *
 * Что считать серым. Чем теплее свет, тем больше R/G и меньше B/G, а их
 * произведение почти не меняется. Измерено на cv2003 по серой стене: 0.49 и
 * 0.57 (произведение 0.28) под одной лампой, 0.70 и 0.46 (0.32) под другой,
 * тёплой. Отсюда коридор ниже; насыщенный красный (R/G = 1.7) в него не входит.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "isp_awb.h"
#include "isp_core.h"
#include "isp_stat.h"

#define REG_WB_LO	0x570u	/* R | G << 16; в повёрнутом кадре B | G << 16 */
#define REG_WB_HI	0x574u	/* G | B << 16; в повёрнутом кадре G | R << 16 */
#define GAIN_ONE	512u

/* Отношения каналов — в долях 1/1024. */
#define Q		1024u
#define R_MIN		(Q * 35 / 100)
#define R_MAX		(Q * 110 / 100)
#define B_MIN		(Q * 22 / 100)
#define B_MAX		(Q * 90 / 100)
#define PROD_MIN	(Q * 20 / 100)
#define PROD_MAX	(Q * 42 / 100)

/* Темнее — шум и остаток чёрного; светлее — канал мог упереться в потолок. */
#define G_MIN		5u
#define G_MAX		700u

/* Меньше серых ячеек — держим прежние усиления. */
#define CELLS_MIN	24u

/* За шаг проходим четверть пути; меньше 2% не трогаем. */
#define STEP_DIV	4
#define DEAD_PCT	2

static unsigned cur_r, cur_b;
static int moving;	/* идём к цели; иначе ждём ухода за зону */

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

	/* Начав движение, доходим до 2%; потом трогаемся с места только при
	 * уходе вдвое дальше, иначе оттенок дышал бы на шуме замера. */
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
