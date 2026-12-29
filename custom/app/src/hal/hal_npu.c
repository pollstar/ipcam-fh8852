/*
 * hal_npu.c — neural accelerator of ST426-8M through nna.ko.
 *
 * nna.ko (/dev/nna) is Fullhan's own accelerator, it runs model/persondet.nbg.
 * The .nbg extension coincides with VeriSilicon, but the format is its own: models are not
 * interchangeable with V851SE (VIPLite). One class — person, input 512x288 RGB888.
 *
 * This is not YOLO, src/core/yolo.c does not fit here. The output is 4 pairs of uint8 tensors "class, box"
 * (scale 0.0627451, zero 96), square anchors, 12240 in total:
 *   grid 32x18: 24 px (density 4x4) and 48 px (2x2); grid 16x9: 96 px (2x2) and 192 px (1).
 * NMS 0.35. The parameters are in section 4 of the model itself.
 *
 * The frame is VPSS channel 2, 512x288, 4 bytes per pixel R, G, B, 0: the physical address of its buffer is given to the network directly, without a copy (the
 * channel has its own memory, the driver allocates it in any case). Stock instead binds the channel to the network (FH_SYS_BindVpu2Nn),
 * and it computes every frame; here the run rate is set by whoever calls hal_npu_run.
 *
 * Frame freshness: get_chn_frame with waiting clears the readiness flag and waits for the next frame
 * (vpu_get_chn_frame), so a frame left over from the previous run does not get in here.
 *
 * The channel buffer is busy from hal_npu_run to hal_npu_release: the network reads it, and then the frame of the run is written from it too.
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
#define NPU_FPS 10              /* frames per second in the channel: the network does not compute faster than 11 anyway */
#define FRAME_WAIT_MS 300

static struct {
    int up, chn, errs, held;
    struct vpss_frame f;        /* the frame of the run, while held */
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
    return vpss_get_vi_attr(NULL);      /* enables the open channels (vpu_unfreeze_video) */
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
        video_guard_arm();              /* the guard releases its copy of /dev/nna */
}

/* There is one pipeline. */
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

/* persondet.nbg has one class. */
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

/* An RGBA line → Y, and from even lines also UV (chroma is taken from the top left pixel of each group of four). */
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

/* The frame of the run. The driver gave the address, this is ordinary video memory: reading it through /dev/mem is safe. The mapping is uncached,
 * so a line is first copied as a whole: memcpy reads in blocks. */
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
