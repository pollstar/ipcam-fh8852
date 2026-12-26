/* Статистика яркости ISP по каналам байера. Подробности — в isp_stat.c. */
#ifndef ISP_STAT_H
#define ISP_STAT_H

#include <stdint.h>

#define STAT_CELLS	256u	/* сетка 16x16 на весь кадр */
#define STAT_CELL_PX	480u	/* отсчётов канала в ячейке */

enum { STAT_R, STAT_G1, STAT_G2, STAT_B, STAT_PLANES };

struct isp_stat {
	/* Суммы, а не средние: в тенях среднее — единицы, и деление
	 * съело бы точность отношений R/G и B/G. */
	uint32_t sum[STAT_PLANES][STAT_CELLS];
};

/* 0 — прочитано, -1 — статистика не готова. */
int isp_stat_read(struct isp_stat *st);

#endif
