/*
 * hal_npu.c — нейроускоритель ST426-8M через nna.ko: ЗАГЛУШКИ.
 *
 * nna.ko (/dev/nna) — NPU VeriSilicon, исполняет model/persondet.nbg (формат NBG).
 * Формат тот же, что у V851SE (VIPLite), поэтому разбор выхода сети (src/core/yolo.c:
 * сетка, якоря, NMS, классы COCO) переносится как есть — здесь только подача кадра.
 *
 * Что предстоит (API — doc/fh_symbols.txt, 15 имён FH_NNA_*):
 *   init    FH_NNA_InitNet, FH_NNA_GetNetInfo (отсюда же вход сети для hal_npu_input_size)
 *   run     FH_SYS_BindVpu2Nn, FH_NNA_SubmitFrame, FH_NNA_DET_Forward / FH_NNA_DET_Process
 *   deinit  FH_NNA_RleaseGraph (так в бинарнике), FH_NNA_DeInitGraph
 *
 * Параметры квантования выхода брать из FH_NNA_GetNetInfo и класть в hal_npu_out:
 * yolo.c по ним переводит int8 в float.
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
