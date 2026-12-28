/*
 * hal_npu.c — нейроускоритель ST426-8M через nna.ko.
 *
 * nna.ko (/dev/nna) — собственный ускоритель Fullhan, исполняет model/persondet.nbg.
 * Расширение .nbg совпадает с VeriSilicon, но формат свой: с V851SE (VIPLite) модели не
 * взаимозаменяемы. Класс один — человек, вход 512x288 RGB888.
 *
 * Это не YOLO, src/core/yolo.c сюда не подходит. Выход — 4 пары тензоров uint8 «класс, рамка»
 * (масштаб 0.0627451, ноль 96), якоря квадратные, всего 12240:
 *   сетка 32x18: 24 px (плотность 4x4) и 48 px (2x2); сетка 16x9: 96 px (2x2) и 192 px (1).
 * NMS 0.35. Параметры лежат в секции 4 самой модели.
 *
 * Кадр — канал 2 VPSS, 512x288, 4 байта на точку R, G, B, 0: физический адрес его буфера отдаётся сети напрямую, без копии (память у
 * канала своя, драйвер выделяет её в любом случае). Сток вместо этого привязывает канал к сети (FH_SYS_BindVpu2Nn),
 * и та считает каждый кадр; здесь частоту прогонов задаёт тот, кто зовёт hal_npu_run.
 *
 * Свежесть кадра: get_chn_frame с ожиданием сбрасывает признак готовности и ждёт следующий кадр
 * (vpu_get_chn_frame), поэтому кадр, пролежавший с прошлого прогона, сюда не попадает.
 *
 * Буфер канала занят от hal_npu_run до hal_npu_release: сеть читает его, а потом из него же пишется кадр прогона.
 */
#define LOG_TAG "npu"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "core/core.h"
#include "core/log.h"
#include "hal/hal_npu.h"

#include "plat/nna_core.h"
#include "plat/nna_post.h"
#include "plat/video_guard.h"
#include "plat/vpss_core.h"

#define NPU_CHN 2u
#define NPU_FPS 10              /* кадров в секунду в канале: быстрее 11 сеть всё равно не считает */
#define FRAME_WAIT_MS 300

static struct {
    int up, chn, errs, held;
    struct vpss_frame f;        /* кадр прогона, пока held */
    struct nna_net net;
} s;

static void nlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void nlog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

static int chn_up(void)
{
    if (vpss_set_chn_attr(NPU_CHN, s.net.w, s.net.h) < 0 || vpss_open_chn(NPU_CHN) < 0)
        return -1;
    s.chn = 1;
    if (vpss_set_vo_mode(NPU_CHN, VPSS_VO_RGB888) < 0 || vpss_set_frm_ctrl(NPU_CHN, NPU_FPS, 1) < 0)
        return -1;
    return vpss_get_vi_attr(NULL);      /* включает открытые каналы (vpu_unfreeze_video) */
}

int hal_npu_init(const char *model_path)
{
    if (s.up)
        return 0;
    if (nna_open() || nna_load(model_path, &s.net) ||
        nna_post_init(s.net.par, s.net.par_len, s.net.post_ofs, s.net.post_size))
        goto fail;
    if (s.net.ch != 4) {
        nlog("%s: %u bytes per pixel, the channel gives 4", model_path, (unsigned)s.net.ch);
        goto fail;
    }
    if (nna_up())
        goto fail;
    s.up = 1;
    s.errs = 0;
    if (video_guard_arm() < 0)
        nlog("no guard: if vrec is killed the kernel may crash");
    nlog("%s: %ux%u", model_path, (unsigned)s.net.w, (unsigned)s.net.h);
    return 0;
fail:
    nlog("%s: failed to start", model_path);
    hal_npu_deinit();
    return -1;
}

void hal_npu_deinit(void)
{
    int was = s.up;

    hal_npu_close(NULL);
    s.up = 0;
    nna_down();
    if (was)
        video_guard_arm();              /* сторож отпускает свою копию /dev/nna */
}

/* Конвейер один. */
int hal_npu_open(struct pipe *p)
{
    (void)p;
    if (!s.up)
        return -1;
    if (chn_up() == 0)
        return 0;
    nlog("VPSS channel %u: failed to start", NPU_CHN);
    hal_npu_close(p);
    return -1;
}

void hal_npu_close(struct pipe *p)
{
    hal_npu_release(p);
    if (s.chn)
        vpss_chn_down(NPU_CHN);
    s.chn = 0;
}

int hal_npu_info(struct hal_npu_info *info)
{
    if (!s.up)
        return -1;
    info->w = s.net.w;
    info->h = s.net.h;
    info->classes = 1;
    info->kind = "ssd";
    return 0;
}

/* У persondet.nbg класс один. */
const char *hal_npu_label(int cls, char *buf, size_t size)
{
    if (cls == 0)
        snprintf(buf, size, "person");
    else
        snprintf(buf, size, "class%d", cls);
    return buf;
}

static float clip(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

int hal_npu_run(struct pipe *p, float thr, const unsigned char *on, struct hal_npu_result *res)
{
    struct nna_box b[HAL_NPU_MAX_BOX];
    const uint8_t *out;
    double t0, t1;
    int i, n, rc;

    hal_npu_release(p);
    res->n = 0;
    res->infer_ms = res->post_ms = 0;
    res->w = s.net.w;
    res->h = s.net.h;
    if (!s.chn)
        return -1;
    if (vpss_get_frame(NPU_CHN, FRAME_WAIT_MS, &s.f) < 0)
        return 0;
    s.held = 1;
    t0 = now_sec();
    rc = nna_submit(s.f.paddr, (uint64_t)(t0 * 1e6)) || nna_get(&out);
    t1 = now_sec();
    if (rc) {
        if (s.errs++ == 0)
            nlog("inference failed");
        hal_npu_release(p);
        return -1;
    }
    n = on && !on[0] ? 0 : nna_post_decode(out, thr, b, HAL_NPU_MAX_BOX);
    nna_release();
    for (i = 0; i < n; i++) {
        struct hal_npu_box *o = &res->box[res->n];

        *o = (struct hal_npu_box){ clip(b[i].x0), clip(b[i].y0), clip(b[i].x1), clip(b[i].y1), b[i].score, 0 };
        if (o->x0 < o->x1 && o->y0 < o->y1)
            res->n++;
    }
    res->infer_ms = (t1 - t0) * 1e3;
    res->post_ms = (now_sec() - t1) * 1e3;
    return 1;
}

void hal_npu_release(struct pipe *p)
{
    (void)p;
    if (s.held)
        vpss_release_frame(NPU_CHN, s.f.index);
    s.held = 0;
}

/* Строка RGBA → Y, а с чётных строк — ещё и UV (цветность берётся с левой верхней точки каждой четвёрки). */
static void row_nv12(const uint8_t *px, int w, uint8_t *y, uint8_t *uv)
{
    for (int x = 0; x < w; x++, px += 4) {
        int r = px[0], g = px[1], b = px[2];

        y[x] = 16 + ((47 * r + 157 * g + 16 * b + 128) >> 8);
        if (uv && !(x & 1)) {
            uv[x] = 128 + ((-26 * r - 86 * g + 112 * b + 128) >> 8);
            uv[x + 1] = 128 + ((112 * r - 102 * g - 10 * b + 128) >> 8);
        }
    }
}

/* Кадр прогона. Адрес дал драйвер, это обычная видеопамять: читать её через /dev/mem безопасно. Отображение без кэша,
 * поэтому строка сначала копируется целиком: memcpy читает блоками. */
int hal_npu_frame(struct pipe *p, FILE *f)
{
    int w = s.net.w, h = s.net.h, fd, rc = -1;
    size_t row = w * 4, len = row * h;
    uint8_t *line, *y, *uv;
    void *m;

    (void)p;
    if (!s.held || (fd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC)) < 0)
        return -1;
    m = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, s.f.paddr);
    close(fd);
    if (m == MAP_FAILED)
        return -1;
    if ((line = malloc(row + w + w * h / 2))) {
        y = line + row;
        uv = y + w;
        rc = 0;
        for (int i = 0; i < h && !rc; i++) {
            memcpy(line, (const uint8_t *)m + i * row, row);
            row_nv12(line, w, y, i & 1 ? NULL : uv + i / 2 * w);
            rc = fwrite(y, 1, w, f) == (size_t)w ? 0 : -1;
        }
        if (!rc && fwrite(uv, 1, w * h / 2, f) != (size_t)(w * h / 2))
            rc = -1;
        free(line);
    }
    munmap(m, len);
    return rc;
}
