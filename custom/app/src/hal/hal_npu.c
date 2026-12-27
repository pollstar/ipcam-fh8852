/*
 * hal_npu.c — нейроускоритель ST426-8M через nna.ko: ЗАГЛУШКИ.
 *
 * nna.ko (/dev/nna) — собственный ускоритель Fullhan, исполняет model/persondet.nbg.
 * Расширение .nbg совпадает с VeriSilicon, но формат свой: с V851SE (VIPLite) модели не
 * взаимозаменяемы. Класс один — человек, вход 512x288 RGB888.
 *
 * Это не YOLO, src/core/yolo.c сюда не подходит. Выход — 4 пары тензоров int8 «класс, рамка»
 * (масштаб 0.0627451, ноль 96), якоря квадратные, всего 12240:
 *   сетка 32x18: 24 px (плотность 4x4) и 48 px (2x2); сетка 16x9: 96 px (2x2) и 192 px (1).
 * NMS 0.35. Параметры лежат в секции 4 самой модели.
 *
 * Что предстоит (API — doc/fh_symbols.txt, 15 имён FH_NNA_*):
 *   init    FH_NNA_InitNet, FH_NNA_GetNetInfo (отсюда же вход сети для hal_npu_info)
 *   run     FH_SYS_BindVpu2Nn, FH_NNA_SubmitFrame, FH_NNA_DET_Forward / FH_NNA_DET_Process
 *   deinit  FH_NNA_RleaseGraph (так в бинарнике), FH_NNA_DeInitGraph
 *
 * Наружу — готовые рамки (hal_npu.h): x, y, w, h в долях кадра, которые даёт разбор, здесь же
 * переводятся в x0, y0, x1, y1.
 */
#define LOG_TAG "npu"

#include <stddef.h>
#include <stdio.h>

#include "hal/hal_npu.h"

int hal_npu_init(const char *model_path) { (void)model_path; return -1; }
void hal_npu_deinit(void) {}

int hal_npu_info(struct hal_npu_info *info) { (void)info; return -1; }

/* У persondet.nbg класс один. */
const char *hal_npu_label(int cls, char *buf, size_t size)
{
    if (cls == 0)
        snprintf(buf, size, "person");
    else
        snprintf(buf, size, "class%d", cls);
    return buf;
}

int hal_npu_run(struct pipe *p, float thr, const unsigned char *on, struct hal_npu_result *res)
{
    (void)p; (void)thr; (void)on;
    res->n = 0;
    return -1;
}
