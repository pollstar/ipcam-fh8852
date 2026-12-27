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
 *   init    FH_NNA_InitNet, FH_NNA_GetNetInfo (отсюда же вход сети для hal_npu_input_size)
 *   run     FH_SYS_BindVpu2Nn, FH_NNA_SubmitFrame, FH_NNA_DET_Forward / FH_NNA_DET_Process
 *   deinit  FH_NNA_RleaseGraph (так в бинарнике), FH_NNA_DeInitGraph
 *
 * hal_npu_out рассчитан на сырые тензоры YOLO; здесь разбор выхода свой, поэтому перед
 * реализацией контракт hal_npu.h стоит перевести на готовые рамки.
 */
#define LOG_TAG "npu"

#include <stddef.h>

#include "hal/hal_npu.h"

int hal_npu_init(const char *model_path) { (void)model_path; return -1; }
void hal_npu_deinit(void) {}

int hal_npu_input_size(int *w, int *h) { (void)w; (void)h; return -1; }

int hal_npu_run(struct pipe *p, struct hal_npu_out *out)
{
    (void)p; (void)out;
    return -1;
}
