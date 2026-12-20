/*
 * hal_audio.c — звук ST426-8M: ЗАГЛУШКИ (FEAT_AUDIO=0, не собирается).
 *
 * Тракт у SoC есть: 43 имени FH_AC_* в ipcam (doc/fh_symbols.txt) и каталог appfs/voice/
 * с голосовыми подсказками вендора. Чем он разведён на этой плате (внутренний кодек или
 * внешний — есть и FH_AC_Init, и FH_AC_Init_WithExternalCodec) — не проверено.
 *
 * Что предстоит:
 *   захват         FH_AC_Init, FH_AC_Set_Config, FH_AC_AI_Enable,
 *                  FH_AC_AI_GetFrameWithPts (есть и ..Fast), FH_AC_AI_SetVol
 *   воспроизведение FH_AC_AO_Enable, FH_AC_AO_SendFrame, FH_AC_AO_SetVol,
 *                  FH_AC_AO_WaitPlayComplete
 *   AEC/AGC/ANS    FH_AC_AI_Set_Algo_Param / FH_AC_AO_Set_Algo_Param — у вендора свои,
 *                  отдельные библиотеки (как Agc/Ans/Aec у Allwinner) не нужны
 */
#include <stddef.h>

#include "hal/hal_audio.h"

int hal_ai_start(const struct hal_audio_cfg *c) { (void)c; return -1; }
void hal_ai_stop(void) {}

int hal_ai_get(const void **data, unsigned *len, uint64_t *pts_us, int timeout_ms)
{
    (void)data; (void)len; (void)pts_us; (void)timeout_ms;
    return -1;
}

void hal_ai_release(void) {}

int hal_ao_start(const struct hal_audio_cfg *c) { (void)c; return -1; }
void hal_ao_stop(void) {}
int hal_ao_send(const void *data, unsigned len) { (void)data; (void)len; return -1; }
int hal_ao_volume(int percent) { (void)percent; return -1; }
int hal_ao_drain(void) { return -1; }
