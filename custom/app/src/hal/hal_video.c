/*
 * hal_video.c — видеотракт ST426-8M (Fullhan FH8852V201): ЗАГЛУШКИ.
 *
 * Линковаться теперь ЕСТЬ с чем: библиотеки MPP взяты из OpenIPC и проверены на живой
 * камере (custom/tools/get_sdk_libs.sh, пробник src/plat/firstframe.c). Работает
 * инициализация MPP и выделение видеопамяти; упирается всё в тракт VENC — версия
 * библиотеки (2021) разошлась с версией стокового драйвера (2022), и _VENC_QueryChnMem
 * отклоняет h264/h265, хотя JPEG на том же кадре отвечает. Разбор и варианты обхода —
 * doc/fullhan-api.md, раздел «Что выяснено пробником»; состояние — ROADMAP, пункт 4.3.
 *
 * Минимальный тракт, который закроет этот файл и даст первый H.264 на карте:
 *
 *   hal_video_init   FH_SYS_Init_Pre / FH_SYS_Init / FH_SYS_Init_Post, FH_SYS_VmmAlloc*
 *                    (карта mmz известна: README, «Карта памяти»)
 *   hal_vi_start     FH_VPSS_SetViAttr, FH_VPSS_OpenChn, FH_VPSS_SetChnAttr, FH_VPSS_Enable
 *                    сенсор cv2003: I2C 0x35 на /dev/i2c-0, таблицы — ../sensor/cv2003_regs.txt
 *   hal_venc_create  FH_SYS_BindVpu2Enc, FH_VENC_CreateChn, FH_VENC_SetRCAttr,
 *                    FH_VENC_StartRecvPic
 *   hal_venc_get     FH_VENC_GetStream_Block → hal_frame; release — FH_VENC_ReleaseStream
 *   hal_snap_jpeg    jpeg.ko, канал кодера в режиме JPEG
 *
 * Возвращаем -1, а не 0: приложение должно честно не стартовать, а не делать вид, что пишет.
 */
#define LOG_TAG "video"

#include <stdarg.h>
#include <stddef.h>

#include "core/log.h"
#include "hal/hal_video.h"

static void msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

int hal_video_init(void)
{
    msg("видеотракт Fullhan ещё не реализован: нужен SDK FH885XV200 либо реверс сигнатур "
        "(doc/fullhan-api.md)");
    return -1;
}

void hal_video_deinit(void) {}

int hal_vi_start(struct pipe *p) { (void)p; return -1; }
void hal_vi_stop(struct pipe *p) { (void)p; }
void hal_isp_load_cfg(const struct pipe *p, int ir_mode) { (void)p; (void)ir_mode; }

int hal_venc_create(struct pipe *p) { (void)p; return -1; }
void hal_venc_destroy(struct pipe *p) { (void)p; }

int hal_venc_header(const struct pipe *p, const void **data, unsigned *len)
{
    (void)p; (void)data; (void)len;
    return -1;
}

int hal_venc_get(struct pipe *p, struct hal_frame *f, int timeout_ms)
{
    (void)p; (void)f; (void)timeout_ms;
    return -1;
}

void hal_venc_release(struct pipe *p, struct hal_frame *f) { (void)p; (void)f; }
int hal_venc_request_idr(struct pipe *p) { (void)p; return -1; }
int hal_venc_set_bitrate(struct pipe *p, int kbps) { (void)p; (void)kbps; return -1; }

int hal_snap_jpeg(struct pipe *p, void *buf, unsigned len, int quality, int full)
{
    (void)p; (void)buf; (void)len; (void)quality; (void)full;
    return -1;
}
