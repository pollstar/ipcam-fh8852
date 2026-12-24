/*
 * hal_overlay.c — наложение на видео ST426-8M: ЗАГЛУШКИ.
 *
 * Соответствие вызовов:
 *   create  FH_VPSS_OpenOsdtext + FH_VPSS_SetOsd
 *   update  FH_VPSS_SetOsdAddr   (формат ARGB1555 — тот же, что у Allwinner)
 *   show    FH_VPSS_SetOsd
 *   destroy FH_VPSS_CloseOsdtext
 *   маски   FH_VPSS_SetMask / FH_VPSS_ClearMask — один вызов на список прямоугольников
 *   рамки   нечем: контурного примитива у Fullhan нет, hal_box_set навсегда -1
 *
 * Общий osd.c уже отделён и лежит в ipcam-core/src/core/; он зовёт только эти функции,
 * поэтому до их реализации надписей на картинке не будет, но сборка проходит.
 */
#include <stddef.h>

#include "hal/hal_overlay.h"

int hal_overlay_create(int target, int chn, int x, int y, int w, int h)
{
    (void)target; (void)chn; (void)x; (void)y; (void)w; (void)h;
    return -1;
}

int hal_overlay_update(int handle, const uint16_t *argb1555, int w, int h)
{
    (void)handle; (void)argb1555; (void)w; (void)h;
    return -1;
}

int hal_overlay_show(int handle, int on) { (void)handle; (void)on; return -1; }
void hal_overlay_destroy(int handle) { (void)handle; }
void hal_overlay_forget(int handle) { (void)handle; }

int hal_mask_set(int chn, const int *rects, int n)
{
    (void)chn; (void)rects; (void)n;
    return -1;                          /* масок нет → общий код нарисует их наложением */
}

/*
 * Контуров у Fullhan нет: FH_VPSS_SetOsd кладёт готовую картинку, FH_VPSS_SetMask заливает
 * прямоугольник целиком, а примитива «нарисовать рамку» в API не нашлось. Поэтому -1 здесь
 * не заглушка, а окончательный ответ: рамки людей общий код рисует обычным наложением на
 * канале кодера. На фото они тогда не попадут и за GDC-зумом не поедут — так и задумано.
 */
int hal_box_set(int target, int chn, const int *rects, int n, int thick)
{
    (void)target; (void)chn; (void)rects; (void)n; (void)thick;
    return -1;
}
