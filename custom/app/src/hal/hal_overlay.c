/*
 * hal_overlay.c — overlay on ST426-8M video: the VPU graphics layer (GOSD).
 *
 * The VPU itself blends the picture into the frame at the output of a VPSS channel — before the encoder. Hence properties that
 * V851SE does not have: the text overlay gets into everything taken from the channel (H.264 and the full JPEG — they share one channel), and there is no
 * separate region for the JPEG channel. The thumbnail channel is another VPSS channel, it has no overlay.
 *
 * The VPU has four layers for everything. Two are used, both on the encoder channel: 0 — text, 1 — object boxes.
 *
 * Buffer: the hardware reads the picture from physical memory every frame, so it cannot be rewritten in place —
 * half of the old and half of the new would get into the frame. There are two buffers: we draw into the invisible one and switch the address
 * (stock does the same: osd_graph_layer_set_buffer). The memory is libvmm's, there is nothing to free it with, so the block
 * is taken once and survives re-creation of the region; a new one is taken only if the region has grown.
 *
 * Boxes: the VPU has no outline primitive, and an ARGB1555 layer over the whole frame is 4 MB. So layer 1 covers the whole frame, but with one
 * bit per pixel and a palette: 1920x1080 — 253 KiB. Details are at hal_box_set.
 *
 * Masks: the driver has the command (vpu_set_chn_mask), but it only checks the numbers and remembers them, it writes nothing
 * into the registers (vpu_set_mask, vpu_split_mask — doc/disasm/c/gosd_isp_ko.c) — hence -1.
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "core/core.h"
#include "hal/hal_overlay.h"
#include "plat/vpss_core.h"

#define OVL_CHN  0u                     /* VPSS channel under the H.264 encoder (VPSS_CHN in hal_video.c) */
#define OVL_IDX  0u                     /* VPU layer */

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align, const char *name);

static struct {
    int used, shown;
    int x, y, w, h;
    uint32_t paddr;                     /* a block for two buffers */
    uint8_t *vaddr;
    uint32_t half;                      /* bytes per buffer */
    int front;                          /* which buffer is shown now */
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
    ov.shown = 0;                       /* we show it starting with the first picture: the memory still holds garbage */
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

/* The layer lives in the VPU, not in the encoder: a hung JPEG channel does not hold it, there is nothing to forget. */
void hal_overlay_forget(int handle) { (void)handle; }

int hal_mask_set(int chn, const int *rects, int n)
{
    (void)chn; (void)rects; (void)n;
    return -1;
}

/* ---------- object boxes ---------- */

#define BOX_IDX   1u                    /* VPU layer */
#define BOX_MAX   8                     /* as in osd.c */
#define BOX_COLOR 0xff00ff00u           /* ARGB */

static struct {
    uint32_t paddr, stride, size;
    uint8_t *bits;                      /* a bit per pixel, 1 — line; uncached memory */
    int w, h, shown, failed;
    int n, thick, rects[BOX_MAX * 4];   /* what is drawn now */
} bx;

static int box_layer(int on)
{
    struct vpss_gosd g = { .enable = on, .paddr = bx.paddr, .width = bx.w, .height = bx.h, .bpp = 1 };

    return vpss_set_chn_gosd(OVL_CHN, BOX_IDX, &g);
}

/* Memory is taken with the first box: the "boxes" option is not enabled for everyone, and there is nothing to free it with. */
static int box_init(void)
{
    static const uint32_t pal[2] = { 0, BOX_COLOR };
    uint32_t mem[3] = { 0, 0, 0 };

    if (bx.bits)
        return 0;
    if (bx.failed)
        return -1;
    bx.w = pipes[0].width;
    bx.h = pipes[0].height;
    bx.stride = vpss_gosd_stride(bx.w, 1);
    bx.size = bx.stride * bx.h;
    if (buffer_malloc_withname(mem, bx.size, 0x1000, "osd-box") != 0 || !mem[0] || !mem[1]) {
        fprintf(stderr, "overlay: no video memory for boxes (%u bytes)\n", bx.size);
        bx.failed = 1;
        return -1;
    }
    memset((void *)(uintptr_t)mem[1], 0, bx.size);
    if (vpss_set_gosd_palette(OVL_CHN, BOX_IDX, pal, 2)) {
        bx.failed = 1;
        return -1;
    }
    bx.paddr = mem[0];
    bx.bits = (uint8_t *)(uintptr_t)mem[1];
    return 0;
}

/* A rectangle of bits: on — set, otherwise clear. Clipped to the frame. */
static void fill(int x0, int y0, int x1, int y1, int on)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > bx.w) x1 = bx.w;
    if (y1 > bx.h) y1 = bx.h;
    if (x0 >= x1)
        return;
    for (int y = y0; y < y1; y++) {
        uint8_t *row = bx.bits + y * bx.stride;

        for (int b = x0 >> 3; b <= (x1 - 1) >> 3; b++) {
            uint8_t m = 0xff;

            if (b == x0 >> 3)
                m &= 0xff >> (x0 & 7);
            if (b == (x1 - 1) >> 3)
                m &= 0xff << (7 - ((x1 - 1) & 7));
            row[b] = on ? row[b] | m : row[b] & ~m;
        }
    }
}

static void draw(const int *r, int n, int t, int on)
{
    for (; n > 0; n--, r += 4) {
        int x0 = r[0], y0 = r[1], x1 = r[0] + r[2], y1 = r[1] + r[3];

        fill(x0, y0, x1, y0 + t, on);
        fill(x0, y1 - t, x1, y1, on);
        fill(x0, y0, x0 + t, y1, on);
        fill(x1 - t, y0, x1, y1, on);
    }
}

/*
 * Boxes over the frame of the encoder channel. target and chn make no difference: the layer lies on the output of the VPSS channel, so a box gets
 * into both H.264 and the full JPEG — like VIPP outlines on V851SE.
 *
 * There is one buffer, although the hardware reads it every frame: first the new one is drawn, then the old one is erased, and the worst that can
 * get into a frame is both boxes at once. A second buffer would take from the text memory that is scarce with the network loaded.
 * The line is twice as thick as requested, as in the V851SE driver.
 */
int hal_box_set(int target, int chn, const int *rects, int n, int thick)
{
    int t = thick * 2;

    (void)target;
    if (chn != 0)
        return -1;
    if (n <= 0) {
        if (bx.shown && box_layer(0))
            return -1;
        bx.shown = 0;
        if (bx.bits)
            draw(bx.rects, bx.n, bx.thick, 0);
        bx.n = 0;
        return 0;
    }
    if (n > BOX_MAX)
        n = BOX_MAX;
    if (box_init())
        return -1;
    draw(rects, n, t, 1);
    draw(bx.rects, bx.n, bx.thick, 0);
    draw(rects, n, t, 1);               /* where the old box crossed the new one */
    memcpy(bx.rects, rects, n * 4 * sizeof(*rects));
    bx.n = n;
    bx.thick = t;
    if (!bx.shown && box_layer(1))
        return -1;
    bx.shown = 1;
    return 0;
}
