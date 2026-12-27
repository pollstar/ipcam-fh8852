/*
 * hal_overlay.c — наложение на видео ST426-8M: графический слой VPU (GOSD).
 *
 * Картинку в кадр подмешивает сам VPU на выходе канала VPSS — до кодера. Отсюда свойства, которых нет у
 * V851SE: надпись попадает во всё, что берут из канала (H.264 и полный JPEG — у них канал один), а отдельного
 * региона на канал JPEG не бывает. Канал миниатюр — другой канал VPSS, на нём надписи нет.
 *
 * Слоёв у VPU четыре на всё. Общему коду нужен один (текст на канале кодера), он и занят; остальные свободны.
 *
 * Буфер: железо читает картинку из физической памяти каждый кадр, поэтому переписывать её на месте нельзя —
 * в кадр попала бы половина старой и половина новой. Буферов два: рисуем в невидимый и переставляем адрес
 * (так же делает сток: osd_graph_layer_set_buffer). Память — libvmm, освобождать её нечем, поэтому блок
 * берётся один раз и переживает пересоздание региона; новый берётся, только если регион вырос.
 *
 * Маски и рамки: команда масок в драйвере есть (vpu_set_chn_mask), но сток её не зовёт (у него FH_VPSS_SetMask —
 * пустышка), на этом драйвере она никем не проверена — пока -1. Контурного примитива нет вовсе.
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "hal/hal_overlay.h"
#include "plat/vpss_core.h"

#define OVL_CHN  0u                     /* канал VPSS под кодером H.264 (VPSS_CHN в hal_video.c) */
#define OVL_IDX  0u                     /* слой VPU */

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align, const char *name);

static struct {
    int used, shown;
    int x, y, w, h;
    uint32_t paddr;                     /* блок на два буфера */
    uint8_t *vaddr;
    uint32_t half;                      /* байт на буфер */
    int front;                          /* какой буфер сейчас показан */
} ov;

static int apply(int on)
{
    struct vpss_gosd g = {
        .enable = on, .paddr = ov.paddr + ov.front * ov.half,
        .width = ov.w, .height = ov.h, .x = ov.x, .y = ov.y,
    };
    return vpss_set_chn_gosd(OVL_CHN, OVL_IDX, &g);
}

int hal_overlay_create(int target, int chn, int x, int y, int w, int h)
{
    uint32_t need = (uint32_t)w * h * 2, mem[3] = { 0, 0, 0 };

    if (target != HAL_OVL_VENC || chn != 0 || ov.used || w <= 0 || h <= 0)
        return -1;
    if (need > ov.half) {
        if (buffer_malloc_withname(mem, need * 2, 0x1000, "osd") != 0 || !mem[0] || !mem[1]) {
            fprintf(stderr, "overlay: no video memory for %ux2 bytes\n", need);
            return -1;
        }
        ov.paddr = mem[0];
        ov.vaddr = (uint8_t *)(uintptr_t)mem[1];
        ov.half = need;
    }
    ov.x = x; ov.y = y; ov.w = w; ov.h = h;
    ov.front = 0;
    ov.shown = 0;                       /* показываем с первой картинкой: в памяти пока мусор */
    ov.used = 1;
    return 0;
}

int hal_overlay_update(int handle, const uint16_t *argb1555, int w, int h)
{
    if (handle != 0 || !ov.used || w != ov.w || h != ov.h)
        return -1;
    int back = !ov.front;
    memcpy(ov.vaddr + back * ov.half, argb1555, (size_t)w * h * 2);
    ov.front = back;
    if (apply(1)) {
        ov.front = !back;
        return -1;
    }
    ov.shown = 1;
    return 0;
}

int hal_overlay_show(int handle, int on)
{
    if (handle != 0 || !ov.used)
        return -1;
    if (apply(on))
        return -1;
    ov.shown = on;
    return 0;
}

void hal_overlay_destroy(int handle)
{
    if (handle != 0 || !ov.used)
        return;
    if (ov.shown)
        apply(0);
    ov.used = ov.shown = 0;
}

/* Слой живёт в VPU, а не в кодере: зависший канал JPEG его не держит, забывать нечего. */
void hal_overlay_forget(int handle) { (void)handle; }

int hal_mask_set(int chn, const int *rects, int n)
{
    (void)chn; (void)rects; (void)n;
    return -1;
}

/*
 * Контуров у Fullhan нет: слой кладёт готовую картинку, маска заливает прямоугольник целиком, а примитива
 * «нарисовать рамку» в драйвере не нашлось. -1 здесь — окончательный ответ.
 */
int hal_box_set(int target, int chn, const int *rects, int n, int thick)
{
    (void)target; (void)chn; (void)rects; (void)n; (void)thick;
    return -1;
}
