/*
 * defaults.c — what this camera (ST426-8M, Fullhan FH8852V201 + CV2003) sets in the configuration.
 *
 * The boundary is described in ipcam-core/include/core/defaults.h: the common conf.c knows the parsing mechanics
 * and takes the numbers from here. Everything here is measured or taken from stock, not guessed:
 * the source is given for each group.
 */
#include <stdio.h>

#include "core/core.h"
#include "core/defaults.h"

/*
 * Log verbosity: Fullhan has no SDK log of its own with levels (the libraries write to stdout
 * without grading), so the variables exist only for the uniformity of vrec.conf — the keys
 * log_level and log_burst are accepted and affect nothing.
 */
int board_log_level = 1;
int board_log_burst = 0;

/*
 * Frame sizes.
 *
 * The CV2003 sensor reads out only 1920x1080 — confirmed over I2C (ID 0x2004) and by measurements on
 * a live camera; the stock 2560x1440 is obtained by upscaling in VPSS, there is no new detail in it.
 * That is why 1440p is not listed here: there is no point paying memory and bitrate for a stretched picture.
 *
 * Height 1080: that is how many lines the sensor delivers. The encoder itself pads the frame to 1088, a multiple of the macroblock, and
 * writes the cropping into the SPS (ffprobe: 1920x1080, coded_height 1088). A channel of 1088 lines would mean upscaling.
 *
 * Bitrates are not the stock ones. Stock sets 512 kbit/s at 1440p, i.e. 0.007 bits per pixel: the picture
 * falls apart on any motion. Here it is 2 Mbit/s for 1080p at 25 frames — 0.04 bits per pixel,
 * usual for H.264 from a camera, and moderate for recording to SD: 0.9 GB per hour.
 */
static const struct frame_size sizes[] = {
    { 1920, 1080, 2048 },
    { 1280, 720,  1024 },
    { 640,  480,  512 },                /* the second stock stream (venc_width1 / venc_height1) */
};

/*
 * Frame rate. The sensor delivers 25 (measured: PTS step 40 ms), lower rates are obtained by VPSS dropping frames.
 * The list is ascending, as the boundary requires.
 */
static const int fps_steps[] = { 5, 10, 15, 20, 25 };

const struct frame_size *board_frame_sizes(int *n, const int **steps, int *nfps, int *fps_ref)
{
    *n = (int)(sizeof(sizes) / sizeof(sizes[0]));
    *steps = fps_steps;
    *nfps = (int)(sizeof(fps_steps) / sizeof(fps_steps[0]));
    *fps_ref = 25;                      /* the kbps above refer to 25 fps */
    return sizes;
}

void board_defaults(struct vrec_cfg *c)
{
    /* ---------- video: native sensor size and rate ---------- */
    c->vipp = 0;                        /* there is one input: no MIPI switch */
    c->width = 1920;
    c->height = 1080;
    c->fps = 25;
    c->sensor_fps = 25;
    c->kbps = 0;                        /* 0 — from the size table */
    c->gop_sec = 2;                     /* stock keeps a gop of 4 frames; in seconds it is the same order */
    c->rec = 1;
    c->lbc = 0;                         /* Fullhan has no VI->VENC frame compression */

    /* ---------- recording ---------- */
    c->seg_sec = 300;
    c->min_free_mb = 1024;
    snprintf(c->full_policy, sizeof(c->full_policy), "%s", "oldest");
    snprintf(c->container, sizeof(c->container), "%s", "ts");

    /* ---------- network ---------- */
    c->rtsp_port = 554;
    snprintf(c->rtsp_path, sizeof(c->rtsp_path), "%s", "stream");
#if FEAT_WEBRTC
    c->webrtc_port = 8555;              /* UDP: live video on the control page */
#endif
    snprintf(c->status, sizeof(c->status), "%s", VREC_STATUS);

    /* ---------- photo: jpeg.ko, hardware encoder ---------- */
    c->photo_quality = 85;

#if FEAT_PTZ
    /*
     * Pan-tilt platform. pan — stock travel (hw.conf: max_ptz_horizontal_step), by frames ~8200 from end stop to end stop.
     * tilt — less than the stock 1200: the head hits the stop at ~1115 (measured 2026-12-29), and at the stop the step count goes wrong.
     * Degrees are an estimate, only the display in the API knows them, they don't affect control.
     * ptz_period is in 0.1 ms per pan step, 20 is the stock speed (hal_ptz.c).
     */
    c->ptz = 1;
    c->ptz_pan_steps = 8000;
    c->ptz_tilt_steps = 1100;
    /* Scene shift, 1e-5 of the frame per step, for zones and masks (measured on frames 2026-12-29, rotate=1: signs are opposite to the visible ones).
     * pan — for tilt from 780; higher, towards the ceiling, it is smaller: 36 at 650, 31 at 500. */
    c->ptz_pan_shift = -44;
    c->ptz_tilt_shift = 213;
    /* Backlash, measured on frames 2026-12-29: pan 16–21 steps in different places, tilt 34–36. */
    c->ptz_pan_backlash = 18;
    c->ptz_tilt_backlash = 36;
    c->ptz_pan_deg = 350;
    c->ptz_tilt_deg = 92;
    c->ptz_period = 20;
#endif

#if FEAT_NPU
    /* nna.ko, a model in Fullhan format (.nbg, not VeriSilicon): custom/tools/get_model.sh. */
    c->npu = 1;
    c->npu_rate = 3;
    c->npu_thr = 50;
    c->npu_photo = 1;
    snprintf(c->npu_model, sizeof(c->npu_model), "%s", "/mnt/sdcard/custom/app/models/persondet.nbg");
    snprintf(c->npu_classes, sizeof(c->npu_classes), "%s", "person");
#endif

#if FEAT_LIGHT
    /* Thresholds (mV) and hold time are stock: ipcam considers it night below 1200, day above 1500, img_ircut_delay=5.
     * The mode is not set: with an empty light the common code takes off. */
    c->light_night = 1200;
    c->light_day = 1500;
    c->light_hold = 5;
    c->white_bright = 100;              /* of the stock ceiling, see hal_light.c */
    c->white_sec = 30;
#endif

#if FEAT_AUDIO
    /*
     * The microphone is off until it is enabled: the camera is in a living space. When enabled — AAC 16 kHz into the stream and files.
     * mic_gain — ARC steps 0..31 (hal_audio.c), 18 is the stock one (ai_volume=80 * 0.23). Noise reduction on ARC
     * is on, as in stock. Echo cancellation is off: not verified in our build, without it talking through the
     * speaker is half-duplex.
     */
    snprintf(c->audio, sizeof(c->audio), "%s", "off");
    c->audio_rate = 16000;
    c->audio_kbps = 32;
    c->mic_gain = 18;
    c->audio_record = 1;
    c->audio_live = 1;
    c->ans = 1;
    c->aec = 0;
    c->agc = 0;
    c->agc_target = -20;
    c->agc_max_gain = 20;
    c->agc_speed = 6;
    c->agc_noise_floor = -50;
#endif

#if FEAT_SPEAKER
    /* The volume is digital (speaker.c), the hardware one in hal_audio.c is constant. 70 as on V851SE; only
     * the hardware 80 via aoprobe has been checked by ear. */
    c->spk = 1;
    c->spk_volume = 70;
    c->spk_max = 100;
    c->spk_talk_volume = 100;
    c->spk_talk_agc = 1;
#endif

#if FEAT_MOTION
    c->motion_min = 2;                  /* bgm.ko cells with motion */
#endif

#if FEAT_OSD
    c->osd = 1;
    snprintf(c->osd_items, sizeof(c->osd_items), "%s", "time");
    snprintf(c->osd_time_fmt, sizeof(c->osd_time_fmt), "%s", "%Y-%m-%d %H:%M:%S");
    snprintf(c->osd_pos, sizeof(c->osd_pos), "%s", "tl");
#endif

    /* Event recording: there is an NPU, but the user enables the mode (rec_mode). */
    c->event_pre = 5;
    c->event_post = 15;
}
