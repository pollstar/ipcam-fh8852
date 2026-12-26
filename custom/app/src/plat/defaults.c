/*
 * defaults.c — что в настройках задаёт эта камера (ST426-8M, Fullhan FH8852V201 + CV2003).
 *
 * Граница описана в ipcam-core/include/core/defaults.h: общий conf.c умеет механику разбора,
 * а числа берёт отсюда. Всё, что здесь стоит, — замеренное или снятое со стока, не угаданное:
 * источник указан у каждой группы.
 */
#include <stdio.h>

#include "core/core.h"
#include "core/defaults.h"

/*
 * Подробность журнала: своего SDK-журнала с уровнями у Fullhan нет (библиотеки пишут в stdout
 * без градаций), поэтому переменные существуют только ради единообразия vrec.conf — ключи
 * log_level и log_burst принимаются и ни на что не влияют.
 */
int board_log_level = 1;
int board_log_burst = 0;

/*
 * Размеры кадра.
 *
 * Сенсор CV2003 читает только 1920x1080 — это подтверждено по I2C (ID 0x2004) и замерами на
 * живой камере; стоковые 2560x1440 получаются апскейлом в VPSS, новых подробностей в них нет.
 * Поэтому 1440p здесь не перечислен: платить памятью и битрейтом за растянутую картинку незачем.
 *
 * Высота 1080: столько строк отдаёт сенсор. До 1088, кратных макроблоку, кадр дополняет сам кодер и
 * пишет обрезку в SPS (ffprobe: 1920x1080, coded_height 1088). Канал в 1088 строк означал бы апскейл.
 *
 * Битрейты — не стоковые. Сток ставит 512 кбит/с на 1440p, то есть 0.007 бит на точку: картинка
 * сыпется на любом движении. Здесь взято 2 Мбит/с на 1080p при 25 кадрах — 0.04 бит на точку,
 * обычное для H.264 с камеры, и умеренно для записи на SD: 0.9 ГБ в час.
 */
static const struct frame_size sizes[] = {
    { 1920, 1080, 2048 },
    { 1280, 720,  1024 },
    { 640,  480,  512 },                /* второй поток стока (venc_width1 / venc_height1) */
};

/*
 * Частота кадров. Сенсор отдаёт 25 (измерено: шаг PTS 40 мс), меньшие получает VPSS пропуском кадров.
 * Список по возрастанию, как требует граница.
 */
static const int fps_steps[] = { 5, 10, 15, 20, 25 };

const struct frame_size *board_frame_sizes(int *n, const int **steps, int *nfps, int *fps_ref)
{
    *n = (int)(sizeof(sizes) / sizeof(sizes[0]));
    *steps = fps_steps;
    *nfps = (int)(sizeof(fps_steps) / sizeof(fps_steps[0]));
    *fps_ref = 25;                      /* к 25 кадрам отнесены kbps выше */
    return sizes;
}

void board_defaults(struct vrec_cfg *c)
{
    /* ---------- видео: родной размер и частота сенсора ---------- */
    c->vipp = 0;                        /* вход один: коммутатора MIPI нет */
    c->width = 1920;
    c->height = 1080;
    c->fps = 25;
    c->sensor_fps = 25;
    c->kbps = 0;                        /* 0 — по таблице размеров */
    c->gop_sec = 2;                     /* сток держит gop 4 кадра; в секундах это тот же порядок */
    c->rec = 1;
    c->lbc = 0;                         /* сжатия кадров VI->VENC у Fullhan нет */

    /* ---------- запись ---------- */
    c->seg_sec = 300;
    c->min_free_mb = 1024;
    snprintf(c->full_policy, sizeof(c->full_policy), "%s", "oldest");
    snprintf(c->container, sizeof(c->container), "%s", "ts");

    /* ---------- сеть ---------- */
    c->rtsp_port = 554;
    snprintf(c->rtsp_path, sizeof(c->rtsp_path), "%s", "stream");
#if FEAT_WEBRTC
    c->webrtc_port = 8555;              /* UDP: живое видео на странице управления */
#endif
    snprintf(c->status, sizeof(c->status), "%s", VREC_STATUS);

    /* ---------- фото: jpeg.ko, аппаратный кодер ---------- */
    c->photo_quality = 85;

#if FEAT_PTZ
    /*
     * Поворотная платформа: ход снят со стокового hw.conf, не измерен своими руками —
     *   max_ptz_horizontal_step=8000, max_ptz_vertical_step=1200
     *   ptz_horizontal_convert=0, ptz_vertical_convert=0 (направления не инвертированы)
     * Градусы — оценка по виду камеры, их знает только показ в API, на управление не влияют.
     *
     * ptz_period у Fullhan — наносекунды на импульс, а не регистр таймера, как было на
     * Allwinner: смысл другой, поэтому и число другое. 10000 нс = 100 кГц — из середины
     * диапазона motor.ko; под замер на живой камере.
     *
     * По умолчанию выключено: номера GPIO моторов ещё не найдены (ROADMAP 4.6), а включённый PTZ
     * начинает с хоминга ходом в упор — на непроверенных моторах это не должно случаться само.
     */
    c->ptz = 0;
    c->ptz_pan_steps = 8000;
    c->ptz_tilt_steps = 1200;
    c->ptz_pan_deg = 350;
    c->ptz_tilt_deg = 100;
    c->ptz_period = 10000;
#endif

#if FEAT_NPU
    /* nna.ko, модель в формате NBG рядом с приложением. */
    c->npu = 1;
    c->npu_rate = 3;
    c->npu_thr = 50;
    c->npu_photo = 1;
    snprintf(c->npu_model, sizeof(c->npu_model), "%s", "model/persondet.nbg");
    snprintf(c->npu_classes, sizeof(c->npu_classes), "%s", "person");
#endif

#if FEAT_LIGHT
    /* Пороги (мВ) и выдержка — стоковые: ipcam считает ночью меньше 1200, днём больше 1500, img_ircut_delay=5.
     * Режим не задан: с пустым light общий код берёт off. */
    c->light_night = 1200;
    c->light_day = 1500;
    c->light_hold = 5;
    c->white_bright = 100;              /* от стокового потолка, см. hal_light.c */
    c->white_sec = 30;
#endif

#if FEAT_MOTION
    c->motion_min = 2;                  /* ячеек bgm.ko с движением */
#endif

#if FEAT_OSD
    c->osd = 1;
    snprintf(c->osd_items, sizeof(c->osd_items), "%s", "time");
    snprintf(c->osd_time_fmt, sizeof(c->osd_time_fmt), "%s", "%Y-%m-%d %H:%M:%S");
    snprintf(c->osd_pos, sizeof(c->osd_pos), "%s", "tl");
#endif

    /* Записи по событию: NPU есть, но режим включает пользователь (rec_mode). */
    c->event_pre = 5;
    c->event_post = 15;
}
