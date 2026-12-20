/*
 * hal_motion.c — детекция движения ST426-8M через bgm.ko: ЗАГЛУШКИ.
 *
 * bgm.ko (/dev/bgm) — аппаратное моделирование фона: гауссовы смеси и разность кадров.
 * Стоком НЕ ЗАГРУЖАЕТСЯ: load_driver.sh его пропускает, хотя ipcam его ищет
 * (check_bgm_device) и без него работает. При FEAT_MOTION=1 его грузит наш config/init.
 *
 * Что предстоит (API — doc/fh_symbols.txt, 33 имени FH_BGM_*):
 *   enable  FH_BGM_QueryMem / FH_BGM_InitMem, FH_BGM_SetCapality, FH_BGM_SetConfig,
 *           FH_BGM_ADV_Set*Attr (пороги гауссовых смесей, разность кадров), FH_BGM_Enable
 *   poll    FH_VPSS_GetBGMData или FH_BGM_GetHWStatus_EXT → карта;
 *           FH_BGM_GetRunTableRect даёт готовые прямоугольники областей
 *
 * Главное при реализации: карта отдаётся УРОВНЯМИ 0..5, а не сырыми величинами bgm
 * (см. hal_motion.h). Пороги градуировки подбираются на живой камере и живут здесь —
 * у Allwinner они свои и несравнимы.
 */
#include <stddef.h>

#include "hal/hal_motion.h"

int hal_motion_enable(struct pipe *p)
{
    (void)p;
    return 0;                           /* 0 — плата пока не умеет; зоны по движению молчат */
}

void hal_motion_disable(struct pipe *p) { (void)p; }

int hal_motion_poll(struct pipe *p, struct hal_motion_map *m)
{
    (void)p; (void)m;
    return 0;                           /* карты нет */
}
