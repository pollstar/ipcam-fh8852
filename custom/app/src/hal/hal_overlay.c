/*
 * hal_overlay.c — наложение на видео ST426-8M: ЗАГЛУШКИ.
 *
 * Соответствие вызовов выписано в ipcam-core/src/plat-pending/README.md:
 *   create  FH_VPSS_OpenOsdtext + FH_VPSS_SetOsd
 *   update  FH_VPSS_SetOsdAddr   (формат ARGB1555 — тот же, что у Allwinner)
 *   show    FH_VPSS_SetOsd
 *   destroy FH_VPSS_CloseOsdtext
 *   маски   FH_VPSS_SetMask / FH_VPSS_ClearMask — один вызов на список прямоугольников,
 *           пул регионов (как COVER_RGN у Allwinner) не нужен
 *
 * Сам osd.c пока не разделён и лежит в ipcam-core/src/plat-pending/.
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
