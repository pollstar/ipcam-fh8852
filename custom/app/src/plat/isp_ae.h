/* Автоэкспозиция поверх своего ISP. Подробности — в isp_ae.c. */
#ifndef ISP_AE_H
#define ISP_AE_H

struct isp_ae_info {
	unsigned luma;		/* измеренная яркость, линейная, до гамм */
	unsigned target;	/* цель, к которой идём */
	unsigned intt;		/* текущая выдержка в строках */
	unsigned gain;		/* текущее усиление, U.6 (64 = 1.0x) */
	int	 settled;	/* сколько шагов подряд ошибка в зоне */
};

/* target: целевая яркость в единицах замера; 0 — взять умолчание (40). */
int  isp_ae_init(unsigned target);
void isp_ae_close(void);

/* Один шаг регулятора. Возвращает:
 *   -1 ошибка или статистика не готова
 *    0 ничего не меняли (в зоне нечувствительности)
 *    1 изменили выдержку
 *    2 изменили усиление
 *    3 изменили и то и другое
 * info можно передать NULL. */
int  isp_ae_step(struct isp_ae_info *info);

#endif
