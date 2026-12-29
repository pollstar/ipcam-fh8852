/*
 * hal_motion.c — motion on ST426-8M: frame comparison by the bgm.ko block.
 *
 * The input is the luma of a channel 0 frame downscaled 8 times (240x136 at 1080p), written by the VPU itself. This chip
 * has no background modelling, although the module is called that: the block marks pixels that differ from the reference
 * frame by more than 15 units (bgm_core.c). The reference here is the frame 200 ms ago. Adjacent frames (40 ms) are too close for this:
 * on recordings from this camera a 200 ms interval gives 2–9 times more pixels, and a static scene is silent with both.
 *
 * A cell of the 16x9 grid is 15x15 pixels. The level is by the share of changed pixels and only if there was motion nearby on the previous
 * map too: this way flashes, one-off noise and the clock in the text overlay do not trigger (its digit changes once a second, about 2 % of a cell).
 *
 * It runs its own thread: waiting for a frame and the hardware in the encoder thread is not allowed. hal_motion_poll gives the latest map to every
 * video frame, so between updates it repeats.
 */
#define LOG_TAG "motion"

#include <pthread.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

#include "core/core.h"
#include "core/ipcam.h"
#include "core/log.h"
#include "hal/hal_motion.h"

#include "plat/bgm_core.h"
#include "plat/media_consumers.h"
#include "plat/vpss_core.h"

#define COLS 16
#define ROWS 9
#define CELLS (COLS * ROWS)
#define STEP_US 160000                  /* plus waiting for the next frame — 200 ms at 25 fps */
#define STALE_SEC 1.5                   /* map is older — motion is unknown (the channel may also be at 5 fps) */
#define MAX_ERRS 10

/* Share of changed pixels in a cell, %, at which level 1..5 begins. */
static const unsigned char LEVEL[HAL_MOTION_MAX_LEVEL] = { 2, 4, 8, 16, 30 };

static struct {
    pthread_t th;
    int on;
    volatile int stop;
    unsigned char prev[CELLS];          /* levels of the previous map before confirmation; thread only */

    pthread_mutex_t mtx;                /* below — under it */
    unsigned char lv[CELLS];
    double t;                           /* when the map was computed; 0 — not yet */
    int failed;

    unsigned char out[CELLS];           /* handed out; encoder thread only */
} s = { .mtx = PTHREAD_MUTEX_INITIALIZER };

static void mlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void mlog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

/* Bitmap → cell levels. The video memory mapping is uncached, so a line is copied first. */
static void levels(const struct bgm_map *m, unsigned char *lv)
{
    unsigned set[CELLS] = { 0 }, all[CELLS] = { 0 };
    unsigned char row[256];

    for (unsigned y = 0; y < m->h; y++) {
        unsigned base = y * ROWS / m->h * COLS;

        memcpy(row, m->bits + y * m->stride, m->stride);
        for (unsigned x = 0; x < m->w; x++) {
            unsigned c = base + x * COLS / m->w;

            all[c]++;
            set[c] += row[x / 8] >> (x % 8) & 1;
        }
    }
    for (int c = 0; c < CELLS; c++)
        for (lv[c] = 0; lv[c] < HAL_MOTION_MAX_LEVEL && set[c] * 100 >= LEVEL[lv[c]] * all[c] && set[c]; lv[c]++)
            ;
}

/* The highest level in the cell and around it. */
static int around(const unsigned char *lv, int c)
{
    int cx = c % COLS, cy = c / COLS, max = 0;

    for (int y = cy ? cy - 1 : 0; y <= cy + 1 && y < ROWS; y++)
        for (int x = cx ? cx - 1 : 0; x <= cx + 1 && x < COLS; x++)
            if (lv[y * COLS + x] > max)
                max = lv[y * COLS + x];
    return max;
}

static int step(void)
{
    unsigned char now[CELLS], lv[CELLS];
    struct vpss_luma l;
    struct bgm_map m;

    if (vpss_get_bgm(&l) || bgm_diff(l.paddr, &m))
        return -1;
    levels(&m, now);
    if (bgm_set_ref(l.paddr))           /* the same frame is the reference for the next comparison */
        return -1;
    for (int c = 0; c < CELLS; c++) {
        int near = now[c] ? around(s.prev, c) : 0;

        lv[c] = now[c] < near ? now[c] : near;
    }
    memcpy(s.prev, now, sizeof(s.prev));
    pthread_mutex_lock(&s.mtx);
    memcpy(s.lv, lv, sizeof(s.lv));
    s.t = now_sec();
    pthread_mutex_unlock(&s.mtx);
    return 0;
}

static void *motion_thread(void *arg)
{
    int errs = 0;

    (void)arg;
    while (!s.stop && errs < MAX_ERRS) {
        usleep(STEP_US);
        errs = step() ? errs + 1 : 0;
    }
    if (errs) {
        if (errs >= MAX_ERRS)
            mlog("bgm does not answer: no motion detection until the pipeline restarts");
        pthread_mutex_lock(&s.mtx);
        s.failed = errs >= MAX_ERRS;
        pthread_mutex_unlock(&s.mtx);
    }
    return NULL;
}

/* There is one pipeline. */
int hal_motion_enable(struct pipe *p)
{
    struct vpss_luma l;

    if (s.on)
        return 1;
    if (vpss_get_bgm(&l) || l.stride != l.w || l.w / 8 > 256 || bgm_up(media_consumers_fd(MEDIA_CONS_BGM), l.w, l.h)) {
        mlog("bgm failed to start: no motion detection");
        return -1;
    }
    memset(s.prev, 0, sizeof(s.prev));
    s.t = 0;
    s.stop = s.failed = 0;
    if (bgm_set_ref(l.paddr) || pthread_create(&s.th, NULL, motion_thread, NULL)) {
        mlog("motion thread failed to start");
        bgm_down();
        return -1;
    }
    s.on = 1;
    mlog("frame difference on %ux%u, grid %dx%d", (unsigned)l.w, (unsigned)l.h, COLS, ROWS);
    (void)p;
    return 1;
}

/* Called before the VPSS channel is stopped: the thread waits for its frame. */
void hal_motion_disable(struct pipe *p)
{
    (void)p;
    if (!s.on)
        return;
    s.stop = 1;
    pthread_join(s.th, NULL);
    s.on = 0;
    bgm_down();
}

/* Connected regions (by side and by diagonal). */
static int regions(const unsigned char *lv)
{
    unsigned char seen[CELLS] = { 0 };
    int stack[CELLS], n = 0;

    for (int i = 0; i < CELLS; i++) {
        int top = 0;

        if (!lv[i] || seen[i])
            continue;
        n++;
        seen[i] = 1;
        stack[top++] = i;
        while (top) {
            int c = stack[--top], cx = c % COLS, cy = c / COLS;

            for (int y = cy ? cy - 1 : 0; y <= cy + 1 && y < ROWS; y++)
                for (int x = cx ? cx - 1 : 0; x <= cx + 1 && x < COLS; x++) {
                    int k = y * COLS + x;

                    if (lv[k] && !seen[k]) {
                        seen[k] = 1;
                        stack[top++] = k;
                    }
                }
        }
    }
    return n;
}

int hal_motion_poll(struct pipe *p, struct hal_motion_map *m)
{
    int rc;

    (void)p;
    pthread_mutex_lock(&s.mtx);
    rc = !s.on || s.failed ? -1 : s.t && now_sec() - s.t < STALE_SEC;
    if (rc == 1)
        memcpy(s.out, s.lv, sizeof(s.out));
    pthread_mutex_unlock(&s.mtx);
    if (rc != 1)
        return rc;
    m->cells = s.out;
    m->cols = COLS;
    m->rows = ROWS;
    m->regions = regions(s.out);
    return 1;
}
