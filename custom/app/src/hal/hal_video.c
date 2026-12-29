/*
 * hal_video.c — video pipeline of ST426-8M (Fullhan FH8852V201): cv2003 → MIPI → ISP → VPSS → VENC.
 *
 * There are no vendor MPP libraries here: they are from 2021 and the kernel modules from 2022, and the ioctl numbers diverged. The pipeline
 * is built from own modules in src/plat (isp_core, isp_sensor, vpss_core, venc_core, isp_ae, isp_awb), debugged
 * with the ispown probe; of the SDK only libvmm remains — video memory allocation. Here is their order.
 *
 * The order is rigid, each restriction was learned from a failure or a kernel crash:
 *   — open /dev/media_process before the FIRST open of /dev/isp, otherwise the VPSS → VENC binding answers 0x81014102
 *     (media_consumers.c);
 *   — the statistics buffer — before arming VI: the first ISP interrupt without it crashes the kernel (isp_core.c);
 *   — /dev/isp must not be closed without having created a VPSS group: vpu_drv_release reads through a null pointer. So
 *     teardown after an early failure creates the group after all (isp_close);
 *   — the encoder is stopped before the VPSS channel is closed;
 *   — /dev/media_process is closed last, after /dev/isp: otherwise the VPU interrupt walks over freed
 *     memory, and every other stop crashes the kernel (media_consumers.c).
 * Frames come from the sensor only after hal_venc_start: the ISP pipeline is started last, when the encoder is already waiting.
 *
 * There is no AE or AWB in this camera's driver (the stock application ran them), the isp_thread thread runs them.
 */
#define LOG_TAG "video"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/core.h"
#include "core/log.h"
#include "hal/hal_video.h"

#include "plat/isp_ae.h"
#include "plat/isp_awb.h"
#include "plat/isp_core.h"
#include "plat/isp_iq.h"
#include "plat/isp_sensor.h"
#include "plat/jpeg_core.h"
#include "plat/media_consumers.h"
#include "plat/venc_core.h"
#include "plat/video_guard.h"
#include "plat/vpss_core.h"

#define VPSS_CHN 0u
#define VENC_CHN 0u
/* The second VPSS channel is a downscaled frame for thumbnails and snapshots over HTTP. The driver demands memory for it in any
 * case (vpss_init_mem_all), capacity is 704x576. */
#define SENSOR_QUIET_US 100000          /* let frames already started by the sensor arrive: two with a margin */
#define SMALL_CHN 1u
#define SMALL_W 640u
#define SMALL_FPS 10
#define ISP_BUFS 2u                     /* frame buffers of the ISP */
/* Factory picture profile: custom/tools/get_sensor.sh puts it on the card. */
#ifndef ISP_IQ_DIR
#define ISP_IQ_DIR "/mnt/sdcard/custom/app/sensor"
#endif
#define ISP_IQ_DAY ISP_IQ_DIR "/cv2003_mipi_attr.hex"
#define ISP_IQ_NIGHT ISP_IQ_DIR "/cv2003_mipi_night_attr.hex"
#define MIPI_RATE_CODE 9u               /* 800..999 Mbit/s, as in stock */

/* ISP thread: one turn per sensor frame. Exposure and balance — once every 8 turns and staggered: the measurement lags
 * behind the action by a frame or two, and more frequent steps give oscillation instead of convergence. */
#define ISP_TICK_US 40000
#define ISP_CTRL_EVERY 8

#define HEADER_WAIT_S 3.0               /* first keyframe since the sensor start */

static struct {
    int ispfd;
    int regs, sensor, vpss, chn;        /* what is up: teardown goes by these flags */
    int small, jpeg;                    /* optional: height of the thumbnail channel (0 — none) and the JPEG encoder */

    pthread_t th;
    int th_on;
    volatile int th_stop;
    volatile int rot_req;               /* rotation on the fly: the main thread asks, isp_thread performs */
    volatile int rot_rc;
    volatile int mono;                  /* written by the main thread, read by isp_thread */

    unsigned char hdr[256];             /* SPS + PPS */
    unsigned hdr_len;

    struct venc_stream st;              /* frame handed out: between get and release */
    unsigned char *join;                /* a frame of three or more slices, glued into one piece */
    unsigned join_size;

    pthread_mutex_t mtx;                /* ae, awb: written by isp_thread, read by hal_video_json */
    struct isp_ae_info ae;
    struct isp_awb_info awb;
} v = { .ispfd = -1, .rot_req = -1, .mtx = PTHREAD_MUTEX_INITIALIZER };

/* Not msg(): that is the name of a function in util.c, it has its own tag. */
static void vlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vlog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

/* ---------- lifecycle ---------- */

int hal_video_init(void)
{
    if (video_guard_start(&g_stop) < 0)     /* before the first video device: the previous vrec may not have torn down yet */
        return -1;
    return media_process_open() < 0 ? -1 : 0;
}

void hal_video_deinit(void)
{
    media_consumers_close();
    video_guard_end();
    free(v.join);
    v.join = NULL;
    v.join_size = 0;
}

/* ---------- capture ---------- */

static void isp_close(void)
{
    if (v.ispfd < 0)
        return;
    if (!v.vpss) {                      /* failure before VPSS: the group is needed so that closing does not crash the kernel */
        if (vpss_open() || vpss_sys_init_mem())
            vlog("no VPSS group: closing /dev/isp may crash the kernel");
        vpss_close();
    }
    close(v.ispfd);
    v.ispfd = -1;
}

static unsigned sensor_lanes(void)
{
    int (*attr)(char *, uint32_t *) = isp_sensor_attr_hook();
    char name[] = "lane_num";
    uint32_t n = 0;

    return attr && attr(name, &n) == 0 && n ? n : 1;
}

static int isp_up(int rot180, uint32_t *w, uint32_t *h)
{
    v.ispfd = open("/dev/isp", O_RDWR);
    if (v.ispfd < 0) {
        vlog("/dev/isp: %s", strerror(errno));
        return -1;
    }
    if (isp_core_driver_start(v.ispfd) < 0 || isp_core_open() < 0)
        return -1;
    v.regs = 1;
    v.sensor = 1;                       /* and after a failure: bring-up may have stopped halfway */
    isp_core_flipmirror(rot180 ? 3 : 0);
    if (isp_iq_load(ISP_IQ_DAY, 0) < 0) /* before isp_core_start: the profile decides whether DRC is enabled */
        vlog("no sensor profile: gamma and DRC stay on built-in tables");
    else if (isp_iq_load(ISP_IQ_NIGHT, 1) < 0)
        vlog("no night sensor profile: the day one stays in IR mode");
    /* The register survives a vrec restart, so 0 is written too. */
    if (isp_sensor_up(w, h) < 0 || cv2003_flipmirror(rot180 ? 3 : 0) < 0 || isp_mipi_init(sensor_lanes(), MIPI_RATE_CODE, 0) < 0 || isp_core_init(*w, *h) < 0)
        return -1;
    isp_set_vi_pol(isp_sensor_attr_hook());
    if (isp_core_alloc_bufs(v.ispfd, ISP_BUFS) < 0 || isp_sensor_arm(v.ispfd) < 0)
        return -1;
    return 0;
}

/* The command order is taken from a trace of stock; what each does — vpss_core.c and ispown.c. */
static int vpss_up(uint32_t w, uint32_t h, const struct pipe *p)
{
    if (vpss_open() < 0)
        return -1;
    if (vpss_init_mem_all() < 0) {
        vpss_close();                   /* v.vpss stays 0: isp_close will try to create at least the group */
        return -1;
    }
    v.vpss = 1;
    if (vpss_set_vi_attr(w, h) < 0 || vpss_enable(VPSS_CHN) < 0)
        return -1;
    vpss_set_ldc_off(w, h);
    if (vpss_set_chn_attr(VPSS_CHN, p->width, p->height) < 0 || vpss_open_chn(VPSS_CHN) < 0)
        return -1;
    v.chn = 1;
    if (vpss_set_vo_mode(VPSS_CHN, VPSS_VO_SCAN) < 0)
        return -1;
    return 0;
}

/* Thumbnail channel and JPEG encoder. If they did not come up, video goes on without snapshots. */
static void snap_up(const struct pipe *p)
{
#if FEAT_PHOTO
    uint32_t h = (SMALL_W * p->height / p->width + 1) & ~1u;

    if ((unsigned)p->width > SMALL_W) {
        v.small = vpss_set_chn_attr(SMALL_CHN, SMALL_W, h) == 0 && vpss_open_chn(SMALL_CHN) == 0;
        if (v.small && (vpss_set_vo_mode(SMALL_CHN, VPSS_VO_SCAN) < 0 ||
                        vpss_set_frm_ctrl(SMALL_CHN, p->fps < SMALL_FPS ? p->fps : SMALL_FPS, 1) < 0)) {
            vpss_chn_down(SMALL_CHN);
            v.small = 0;
        }
        if (v.small)
            v.small = h;
        else
            vlog("no %ux%u channel: thumbnails will be full size", SMALL_W, (unsigned)h);
    }
    v.jpeg = jpeg_up(media_consumers_fd(MEDIA_CONS_JPEG), p->width, p->height) == 0;
    if (!v.jpeg)
        vlog("JPEG encoder failed to start: no snapshots");
#else
    (void)p;
#endif
}

int hal_vi_start(struct pipe *p)
{
    uint32_t w = 0, h = 0, vi[3];

    if (media_process_open() < 0 || isp_up(p->rot180, &w, &h) || vpss_up(w, h, p)) {
        vlog("capture failed to start");
        hal_vi_stop(p);
        return -1;
    }
    media_consumers_open();
    if (vpss_set_frm_ctrl(VPSS_CHN, p->fps, 1) < 0)
        vlog("frame rate %d not set, the channel runs at the sensor rate", p->fps);
    snap_up(p);
    /* Reading the input attributes "unfreezes" video as a side effect; stock does it twice, around ycmean. */
    vpss_get_vi_attr(vi);
    vpss_open_ycmean();
    vpss_get_vi_attr(vi);
    vlog("sensor %ux%u, channel %dx%d @ %d", (unsigned)w, (unsigned)h, p->width, p->height, p->fps);
    return 0;
}

/* Takes about 5.5 s, and it cannot be sped up from here: on close isp.ko and enc.ko wait for their threads to respond
 * (isp_driver_release, vpu_send_thd_uninit, hhe_sys_uninit — up to 100 msleep(1) calls each). The stop timeout in
 * app.conf (STOP_WAIT) is chosen with this margin. */
void hal_vi_stop(struct pipe *p)
{
    (void)p;
    /* The sensor first: without frames ISP and VPU interrupts do not arrive, and the drivers tear down in silence. The VPU driver
     * frees the group before it removes its interrupt. */
    if (v.sensor) {
        isp_sensor_down();
        usleep(SENSOR_QUIET_US);
    }
    v.sensor = 0;
    video_guard_disarm();               /* no more frames from here on, and the close here must be the last */
    if (v.jpeg)
        jpeg_down();
    v.jpeg = 0;
    if (v.small)
        vpss_chn_down(SMALL_CHN);
    v.small = 0;
    if (v.chn)
        vpss_chn_down(VPSS_CHN);
    v.chn = 0;
    if (v.vpss)
        vpss_close();
    isp_close();                        /* looks at v.vpss */
    v.vpss = 0;
    media_consumers_close();            /* after /dev/isp */
    if (v.regs)
        isp_core_close();
    v.regs = 0;
}

/* Night with IR is B/W: without the filter the frame is magenta. The factory night profile (its own gamma, noise reduction, sharpness,
 * exposure target) is set by isp_thread on noticing v.mono: only it touches the driver and registers on the fly. White balance freezes for this time (isp_thread): under IR it would drift
 * far, and the morning frame would start with a wrong colour. */
void hal_isp_load_cfg(const struct pipe *p, int ir_mode)
{
    (void)p;
    v.mono = ir_mode == IR_MONO;
    isp_core_mono(v.mono);
}

/* Rotation on the fly. The sensor I2C, register 0x28 and the balance gains are touched on the fly only by isp_thread, so
 * it does the work, and here is a request and a wait for the answer. */
int hal_vi_rotate(struct pipe *p, int rot180)
{
    int i;

    (void)p;
    if (!v.th_on)
        return -1;
    v.rot_rc = -1;
    __sync_synchronize();
    v.rot_req = !!rot180;
    for (i = 0; i < 100 && v.rot_req >= 0; i++)
        usleep(10000);
    if (__sync_lock_test_and_set(&v.rot_req, -1) >= 0)
        return -1;                      /* the thread does not respond: the request is withdrawn */
    __sync_synchronize();
    return v.rot_rc;
}

static void rotate_step(void)
{
    unsigned bits = v.rot_req ? 3 : 0;

    v.rot_rc = cv2003_flipmirror(bits);
    if (v.rot_rc == 0) {
        isp_core_flipmirror_live(bits);
        isp_awb_reapply();
    }
    __sync_synchronize();
    v.rot_req = -1;
}

static void *isp_thread(void *arg)
{
    int ae = isp_ae_init(isp_iq_ae_target()) == 0;   /* 0 (no profile) — default target */
    unsigned n, errs = 0, awb_from = 0;
    int night = 0;                      /* which profile is in place: 0 day, 1 night */

    (void)arg;
    if (!ae)
        vlog("auto exposure is off");
    isp_awb_init();
    if (!isp_iq_loaded()) {
        isp_core_nr_by_gain(64);
    } else {
        struct isp_awb_info wi;

        if (isp_iq_start(v.ispfd, 64) < 0)
            vlog("sensor profile was not applied in full");
        isp_iq_by_gain(64, 337); /* before the first AE step: day, one exposure step */
        isp_awb_get(&wi);
        isp_iq_by_wb(wi.r_gain, wi.b_gain);
    }
    for (n = 0; !v.th_stop; n++) {
        struct isp_ae_info ai;
        struct isp_awb_info wi;

        if (v.rot_req >= 0) {
            rotate_step();
            awb_from = n + ISP_CTRL_EVERY;      /* the measurement is still from the previous frame: red and blue are swapped in it */
        }
        if (v.mono != night) {
            unsigned gain, intt;

            night = v.mono;
            pthread_mutex_lock(&v.mtx);
            gain = v.ae.gain ? v.ae.gain : 64;
            intt = v.ae.intt ? v.ae.intt : 337;
            pthread_mutex_unlock(&v.mtx);
            if (isp_iq_set_night(v.ispfd, night, gain, intt) > 0) {
                isp_ae_set_target(isp_iq_ae_target());
                if (!night) {
                    isp_awb_get(&wi);
                    isp_iq_by_wb(wi.r_gain, wi.b_gain);
                }
            }
        }
        if (isp_core_run_once(v.ispfd) && ++errs == 3) {
            vlog("ISP statistics failed: exposure and white balance are frozen");
            break;
        }
        if (ae && n && n % ISP_CTRL_EVERY == 0 && isp_ae_step(&ai) >= 0) {
            pthread_mutex_lock(&v.mtx);
            v.ae = ai;
            pthread_mutex_unlock(&v.mtx);
            if (isp_iq_loaded())
                isp_iq_by_gain(ai.gain, ai.intt);
            else
                isp_core_nr_by_gain(ai.gain);
        }
        if (!v.mono && n >= awb_from && n % ISP_CTRL_EVERY == ISP_CTRL_EVERY / 2 && isp_awb_step(&wi) >= 0) {
            pthread_mutex_lock(&v.mtx);
            v.awb = wi;
            pthread_mutex_unlock(&v.mtx);
            isp_iq_by_wb(wi.r_gain, wi.b_gain);
        }
        usleep(ISP_TICK_US);
    }
    if (ae)
        isp_ae_close();
    return NULL;
}

/* ---------- encoder ---------- */

int hal_venc_create(struct pipe *p)
{
    struct venc_cfg c = {
        .chn = VENC_CHN, .w = p->width, .h = p->height, .fps = p->fps,
        .gop = cfg.gop_sec * p->fps, .kbps = p->kbps, .profile = 77,
    };

    v.hdr_len = 0;
    if (venc_up(&c) < 0) {
        venc_down();
        return -1;
    }
    return 0;
}

/* SPS and PPS are from the head of the queue. The frame is not removed in the process: venc_get only looks, and it will also be
 * the first frame of the encoder stream. */
static int header_from(const struct venc_stream *s)
{
    unsigned i, n = 0;

    for (i = 0; i < s->nnal; i++) {
        if (s->nal[i].type != 7 && s->nal[i].type != 8)
            continue;
        if (n + s->nal[i].len > sizeof(v.hdr)) {
            vlog("SPS/PPS of %u bytes do not fit", n + s->nal[i].len);
            return -1;
        }
        memcpy(v.hdr + n, s->nal[i].data, s->nal[i].len);
        n += s->nal[i].len;
    }
    if (!n)
        return -1;
    v.hdr_len = n;
    return 0;
}

static void wait_header(void)
{
    double end = now_sec() + HEADER_WAIT_S;
    struct venc_stream s;

    while (!v.hdr_len && now_sec() < end) {
        int r = venc_get(&s);

        if (r < 0)
            return;
        if (r && header_from(&s))
            venc_release(&s);           /* not a keyframe: there is nothing to decode it from anyway */
    }
}

int hal_venc_start(struct pipe *p)
{
    int e;

    (void)p;
    if (venc_start(media_consumers_fd(MEDIA_CONS_MEDIA), VPSS_CHN) < 0)
        return -1;
    if (video_guard_arm() < 0)
        vlog("no guard: if vrec is killed the kernel may crash");
    if (isp_core_start() < 0 || isp_sensor_kick() < 0)
        return -1;
    v.th_stop = 0;
    e = pthread_create(&v.th, NULL, isp_thread, NULL);
    if (e) {
        vlog("ISP thread: %s", strerror(e));
        return -1;
    }
    v.th_on = 1;
    wait_header();
    if (!v.hdr_len)
        vlog("no key frame for %.0f s after start", HEADER_WAIT_S);
    return 0;
}

void hal_venc_stop(struct pipe *p)
{
    (void)p;
    if (v.th_on) {
        v.th_stop = 1;
        pthread_join(v.th, NULL);
        v.th_on = 0;
    }
    venc_stop();
}

/* The driver frees the channel memory when /dev/enc is closed; it may be closed even before the VPSS channel — the binding is already removed. */
void hal_venc_destroy(struct pipe *p)
{
    (void)p;
    venc_down();
    v.hdr_len = 0;
}

int hal_venc_header(const struct pipe *p, const void **data, unsigned *len)
{
    (void)p;
    if (!v.hdr_len)
        return -1;
    *data = v.hdr;
    *len = v.hdr_len;
    return 0;
}

/* The slices of a frame go in one or two pieces. There are gaps between NALs in the encoder buffer, so only what lies
 * back to back counts as a piece. More than two pieces (many slices) are glued by copying. */
static int frame_parts(const struct venc_stream *s, struct hal_frame *f)
{
    const struct venc_nal *sl[VENC_MAX_NAL];
    unsigned i, n = 0, len = 0;

    for (i = 0; i < s->nnal; i++) {
        if (s->nal[i].type == 7 || s->nal[i].type == 8)
            continue;
        sl[n++] = &s->nal[i];
        len += s->nal[i].len;
    }
    if (!n)
        return -1;
    if (n <= 2) {
        f->a = sl[0]->data;
        f->la = sl[0]->len;
        f->b = n > 1 ? sl[1]->data : NULL;
        f->lb = n > 1 ? sl[1]->len : 0;
        return 0;
    }
    if (len > v.join_size) {
        unsigned char *b = realloc(v.join, len);

        if (!b)
            return -1;
        v.join = b;
        v.join_size = len;
    }
    for (i = 0, len = 0; i < n; i++) {
        memcpy(v.join + len, sl[i]->data, sl[i]->len);
        len += sl[i]->len;
    }
    f->a = v.join;
    f->la = len;
    f->b = NULL;
    f->lb = 0;
    return 0;
}

int hal_venc_get(struct pipe *p, struct hal_frame *f, int timeout_ms)
{
    double end = now_sec() + timeout_ms / 1000.0;

    (void)p;
    do {
        int r = venc_get(&v.st);

        if (r < 0)
            return -1;
        if (!r)
            continue;
        if (v.st.key)
            header_from(&v.st);
        if (frame_parts(&v.st, f)) {
            vlog("frame of %u NAL, %u bytes dropped: no slices or no memory", v.st.nnal, v.st.len);
            venc_release(&v.st);
            continue;
        }
        f->pts_us = v.st.pts_us;
        f->key = v.st.key;
        f->priv = &v.st;
        return 1;
    } while (now_sec() < end);
    return 0;
}

void hal_venc_release(struct pipe *p, struct hal_frame *f)
{
    (void)p;
    if (f->priv)
        venc_release(f->priv);
    f->priv = NULL;
}

int hal_venc_request_idr(struct pipe *p) { (void)p; return venc_request_idr(); }
int hal_venc_set_bitrate(struct pipe *p, int kbps) { (void)p; return venc_set_bitrate(kbps); }

/* ---------- state ---------- */

void hal_video_json(struct json *j)
{
    struct isp_ae_info ae;
    struct isp_awb_info awb;

    pthread_mutex_lock(&v.mtx);
    ae = v.ae;
    awb = v.awb;
    pthread_mutex_unlock(&v.mtx);
    json_obj(j, "isp");
    json_uint(j, "luma", ae.luma);              /* measured luma and target */
    json_uint(j, "luma_target", ae.target);
    json_uint(j, "exposure", ae.intt);          /* sensor lines */
    json_num(j, "gain", ae.gain / 64.0, 2);
    json_num(j, "wb_r", awb.r_gain / 512.0, 2);
    json_num(j, "wb_b", awb.b_gain / 512.0, 2);
    json_end(j);
}

/* ---------- snapshot ---------- */

/* The JPEG encoder does not change the size, so there are two sizes: the H.264 encoder frame and the thumbnail channel. */
int hal_snap_get(struct pipe *p, int width, int quality, struct hal_snap *s)
{
    struct jpeg_frame f;
    int small = v.small && width > 0 && width <= (int)SMALL_W;
    int r;

    if (!v.jpeg)
        return -1;
    while ((r = jpeg_shot(media_consumers_fd(MEDIA_CONS_MEDIA), small ? SMALL_CHN : VPSS_CHN, quality, &f)) == 1 &&
           quality > 60)
        quality -= 10;                  /* did not fit into the buffer: coarser, but there will be a snapshot */
    if (r)
        return -1;
    s->data = f.data;
    s->len = f.len;
    s->w = small ? (int)SMALL_W : p->width;
    s->h = small ? v.small : p->height;
    return 0;
}

void hal_snap_release(struct pipe *p, struct hal_snap *s)
{
    (void)p;
    (void)s;
    jpeg_release();
}
