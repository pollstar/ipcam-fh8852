/* Автоматический баланс белого. Подробности — в isp_awb.c. */
#ifndef ISP_AWB_H
#define ISP_AWB_H

struct isp_awb_info {
	unsigned r_gain;	/* усиления, 512 = 1.0x; зелёный всегда 512 */
	unsigned b_gain;
	unsigned cells;		/* сколько ячеек из 256 сочтено серыми */
};

/* Звать после isp_core_start: начальные усиления берутся из регистров. */
void isp_awb_init(void);

/* Текущие усиления без шага. */
void isp_awb_get(struct isp_awb_info *info);

/* Переписать усиления после isp_core_flipmirror_live: красный и синий меняются местами. */
void isp_awb_reapply(void);

/* Один шаг: 1 — усиления изменены, 0 — менять нечего,
 * -1 — нет статистики или серого в кадре мало. info можно передать NULL. */
int  isp_awb_step(struct isp_awb_info *info);

#endif
