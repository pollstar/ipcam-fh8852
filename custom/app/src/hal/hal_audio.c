/*
 * hal_audio.c — audio of ST426-8M: speaker and microphone. Written after the stock ipcam.
 *
 * The sequence was taken by reading the code (doc/stock-architecture.md, 3.8; doc/disasm/c/audio_stock.c) and
 * verified on the camera with the aoprobe probe (2026-12-27, 8 kHz): the commands go through, output runs at audio pace.
 * Sounds clean (tone and stock voice prompt, volume 80).
 * Microphone verified with the aiprobe probe (2026-12-28): 8 and 16 kHz, steady pace, no losses; not checked by ear.
 *
 * HOW STOCK DOES IT. Audio is handled not by Linux but by the second core — an ARC with RT-Thread
 * (rtthread_arc.bin, loaded by xbus_rpc.ko). There is no ALSA or /dev/dsp. FH_AC_* in ipcam are thin wrappers:
 * each assembles a request and sends it to the ARC with a single ioctl on /dev/rtxbus.
 *
 *   request    { u32 expected_reply, u16 reply_space, u16 request_length } + body { u32 command, s32 result, ... }
 *              lengths are counted from the body; the driver puts the ARC reply over the body (xbus_ioctl in xbus_rpc.ko)
 *   command    0x01000000 | group << 18 | number. Group 1 is under a common lock in the driver; frames and
 *              waiting go without a group, so that a long call does not lock out the others
 *   memory     the ARC gives the physical address and size of a shared area, it is mapped with mmap of the same
 *              descriptor; the TAIL of the area is the output buffer. A frame is copied there and a command with the length is sent
 *   capture    in stock is enabled together with output by one command (AC_SYNC): echo cancellation needs a common clock.
 *              While it is running, output stays configured all the time, and hal_ao_start/_stop touch only volume and amplifier
 *   amplifier  GPIO 26, enabled by ZERO (hw.conf: speaker_level=0). Stock keeps it on only
 *              for the duration of playback
 *
 * Stock plays 8 kHz (can also do 16), mono, S16, in frames of exactly 320 samples (40 ms). The voice prompts
 * in /usr/app/voice/<language>/ are raw A-law 8 kHz without a header.
 *
 * The numbers are valid only for product=WS03T (amplifier) and for the stock ARC firmware (commands).
 */
#define LOG_TAG "audio"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "core/log.h"
#include "hal/hal_audio.h"

#define XBUS       "/dev/rtxbus"
#define XBUS_RPC   0x20000000u          /* request to the ARC */
#define XBUS_ACLK  0x40000000u          /* enable the codec clocks: ac_clk, acodec_pclk, acodec_mclk */

#define AC(n)      (0x01040000u | (n))  /* group 1 */
#define AC_INIT       AC(0x04)          /* { external_codec } -> { physical address, size, output buffer size } */
#define AC_SET_CONFIG AC(0x05)
#define AC_AI_ENABLE  AC(0x06)
#define AC_AI_DISABLE AC(0x07)
#define AC_AO_ENABLE  AC(0x08)
#define AC_AO_DISABLE AC(0x0a)
#define AC_AI_VOL     AC(0x0f)          /* microphone gain: stock sets 0..23 (volume * 0.23) */
#define AC_AI_MICIN   AC(0x10)          /* preamplifier: always 2 in stock */
#define AC_AO_VOL     AC(0x11)          /* analogue output gain: stock sets 4, at volume 0 — 0 */
#define AC_AO_DVOL    AC(0x1c)          /* digital volume: stock passes 1..100 */
#define AC_SYNC       AC(0x21)          /* enable capture and output at once: common clock, needed for echo cancellation */
#define AC_ALGO       AC(0x22)          /* { what, AI=1/AO=0, length } + data */
#define AC_AI_GET     0x01008000u       /* -> { length, physical address in the shared area, u64 timestamp, us }; waits for a frame */
#define AC_AO_SEND    0x01008002u       /* { length, physical address of the output buffer }; waits for room in the queue */
#define AC_AO_WAIT    0x01000003u       /* waits until playback finishes */

#define ALGO_GET   0x83u
#define ALGO_SET   0x04u
#define ALGO_LEN   0xea                 /* that is how much stock reads and writes */
#define MIC_MAX    31                   /* microphone gain steps: the volume grows up to 31 */

#define IO_MIC_IN  0
#define IO_SPK_OUT 2                    /* FH_AC_SPK_OUT */
#define PERIOD     320                  /* samples per frame: stock does so for both 8 and 16 kHz */
#define FRAME      (PERIOD * 2)         /* bytes */
#define MAP_MAX    (4u << 20)           /* the area is 0x9000 in stock; beyond that the reply is garbage */

#define GPIO       "/sys/class/gpio"    /* the directories are named GPIO<N>, not gpio<N> */
#define AMP_GPIO   26
#define AMP_ON     0

static struct {
    pthread_mutex_t mtx;
    int fd;
    uint8_t *map;
    size_t map_len;
    uint8_t *ao;                        /* output buffer: the tail of the shared area */
    uint32_t ao_phys, ao_max;
    uint32_t phys;                      /* physical address of the area: capture frames are located by it */
    int on;                             /* output is enabled */
    int ai_on, ai_rate, ai_vol, ao_rate;    /* capture is enabled; the rates the ARC is configured with */
    int volume;
    uint8_t carry[FRAME];               /* incomplete frame until the next call */
    unsigned carry_len;
} A = { .mtx = PTHREAD_MUTEX_INITIALIZER, .fd = -1, .volume = 100 };

static void alog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void alog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

/* ---------- requests to the ARC ---------- */

struct xhdr { uint32_t want; uint16_t room, len; };

/*
 * One request. body is the whole body (command, result, parameters), len is its length, reply is how much we expect back:
 * the reply lands in body, there must be enough room there.
 * 0 — done; otherwise a code in the log: 0x804f.... — transport (0x804f0006 — the ARC did not answer), 0x8013.... — audio.
 * These are not errno, do not apply strerror to them.
 */
static int rpc(const char *what, uint32_t *body, unsigned len, unsigned reply)
{
    union { struct xhdr h; uint32_t w[2 + 7 + (ALGO_LEN + 3) / 4]; } m;
    uint32_t cmd = body[0];
    int rc;

    if (len > sizeof(m) - sizeof(m.h) || reply > sizeof(m) - sizeof(m.h))
        return -1;
    m.h.want = reply;
    m.h.room = reply;
    m.h.len = len;
    body[1] = 0;
    memcpy(m.w + 2, body, len);
    rc = ioctl(A.fd, XBUS_RPC, &m);
    if (rc >= 0)
        rc = (int)m.w[3];
    if (rc) {
        alog("%s (0x%08x): 0x%08x", what, (unsigned)cmd, (unsigned)rc);
        return -1;
    }
    memcpy(body, m.w + 2, reply);
    return 0;
}

/* A command with one word: the parameter goes there, a value comes back. */
static int rpc1(const char *what, uint32_t cmd, uint32_t arg)
{
    uint32_t b[3] = { cmd, 0, arg };

    return rpc(what, b, sizeof(b), sizeof(b));
}

/*
 * Right after FH_AC_Init stock reads the output processing parameters, zeroes a 16-bit field in them at
 * offset 6 and writes them back. What this field is has not been established (looks like a switch of one of
 * the algorithms); we repeat it as is. A failure does not cancel audio.
 */
static void ao_algo_as_stock(void)
{
    uint32_t b[5 + (ALGO_LEN + 3) / 4];
    unsigned len = 5 * 4 + ALGO_LEN;

    memset(b, 0, sizeof(b));
    b[0] = AC_ALGO; b[2] = ALGO_GET; b[3] = 0; b[4] = ALGO_LEN;
    if (rpc("AO_Get_Algo_Param", b, len, len))
        return;
    memset((uint8_t *)(b + 5) + 6, 0, 2);
    b[0] = AC_ALGO; b[2] = ALGO_SET; b[3] = 0; b[4] = ALGO_LEN;
    rpc("AO_Set_Algo_Param", b, len, len);
}

/* Open the bus and get the shared memory. Once per process, like FH_AC_Init: we do not close it back —
 * the driver itself reports the last close of /dev/rtxbus to the ARC, and what the ARC resets on that is unknown. */
static int bus_open(void)
{
    uint32_t b[6] = { AC_INIT, 0, 0 /* built-in codec */, 0, 0, 0 };
    long page = sysconf(_SC_PAGESIZE);
    void *p;

    if (A.fd >= 0)
        return 0;
    A.fd = open(XBUS, O_RDWR | O_CLOEXEC);
    if (A.fd < 0) {
        alog("%s: %s", XBUS, strerror(errno));
        return -1;
    }
    if (ioctl(A.fd, XBUS_ACLK, 0)) {
        alog("codec clocks: %s", strerror(errno));
        goto fail;
    }
    if (rpc("AC_Init", b, sizeof(b), sizeof(b)))
        goto fail;
    /* b[3] physical address, b[4] area size, b[5] size of the output buffer at its end */
    if (!b[4] || b[4] > MAP_MAX || b[5] < FRAME || b[5] > b[4] || b[3] % (uint32_t)page) {
        alog("AC_Init: shared memory looks wrong: phys 0x%08x size 0x%x ao 0x%x",
             (unsigned)b[3], (unsigned)b[4], (unsigned)b[5]);
        goto fail;
    }
    p = mmap(NULL, b[4], PROT_READ | PROT_WRITE, MAP_SHARED, A.fd, (off_t)b[3]);
    if (p == MAP_FAILED) {
        alog("mmap 0x%08x+0x%x: %s", (unsigned)b[3], (unsigned)b[4], strerror(errno));
        goto fail;
    }
    A.map = p;
    A.map_len = b[4];
    A.phys = b[3];
    A.ao_max = b[5];
    A.ao = A.map + (b[4] - b[5]);
    A.ao_phys = b[3] + (b[4] - b[5]);
    alog("shared memory: phys 0x%08x size 0x%x, ao buffer 0x%x at 0x%08x",
         (unsigned)b[3], (unsigned)b[4], (unsigned)A.ao_max, (unsigned)A.ao_phys);
    ao_algo_as_stock();
    return 0;
fail:
    close(A.fd);
    A.fd = -1;
    return -1;
}

/* ---------- amplifier ---------- */

static int put(const char *path, const char *val)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC), e = 0;

    if (fd < 0) {
        alog("%s: %s", path, strerror(errno));
        return -1;
    }
    if (write(fd, val, strlen(val)) != (ssize_t)strlen(val))
        e = errno ? errno : EIO;
    close(fd);
    if (e)
        alog("%s: '%s': %s", path, val, strerror(e));
    return e ? -1 : 0;
}

/* The first access also makes the pin an output; "high"/"low" set direction and level at once, without a click. */
static int amp(int on)
{
    char path[48], num[8];
    int level = on ? AMP_ON : !AMP_ON;

    snprintf(path, sizeof(path), GPIO "/GPIO%d/direction", AMP_GPIO);
    if (access(path, F_OK)) {
        snprintf(num, sizeof(num), "%d", AMP_GPIO);
        if (put(GPIO "/export", num))
            return -1;
    }
    return put(path, level ? "high" : "low");
}

/* ---------- output ---------- */

static int volume_set(int percent)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    A.volume = percent;
    /* as p_audio_output_set_volume: zero is analogue 0 and digital 1, otherwise analogue 4 */
    if (rpc1("AO_SetVol", AC_AO_VOL, percent ? 4 : 0) ||
        rpc1("AO_SetDigitalVol", AC_AO_DVOL, percent ? (uint32_t)percent : 1))
        return -1;
    return 0;
}

static int frame_send(const uint8_t *pcm, unsigned len)
{
    uint32_t b[4] = { AC_AO_SEND, 0, len, A.ao_phys };

    memcpy(A.ao, pcm, len);
    return rpc("AO_SendFrame", b, sizeof(b), sizeof(b));
}

static int io_config(int io, int rate, int vol)
{
    uint32_t cfg[2 + 8] = {
        AC_SET_CONFIG, 0, (uint32_t)io, (uint32_t)rate, 16 /* bits */, 0 /* PCM */, 1 /* channel mask */,
        PERIOD, (uint32_t)vol, 4 /* tail of FH_AC_Set_Config_Ext, always 4 in stock */
    };

    return rpc("AC_Set_Config", cfg, sizeof(cfg), 8);
}

/* Capture together with output, like FUN_003126a4 of stock. Capture starts over in the process. */
static int sync_start(int ai_rate, int ao_rate)
{
    rpc1("AI_Disable", AC_AI_DISABLE, 0);
    if (io_config(IO_MIC_IN, ai_rate, A.ai_vol))
        return -1;
    rpc1("AO_Disable", AC_AO_DISABLE, 0);
    if (io_config(IO_SPK_OUT, ao_rate, A.volume) || rpc1("AI_AO_SYNC_Enable", AC_SYNC, 0))
        return -1;
    A.ai_rate = ai_rate;
    A.ao_rate = ao_rate;
    return 0;
}

/*
 * Capture processing on the ARC. The table is g_ses_talk_param of stock (it always uses it), 16-bit words. The ARC keeps
 * it until reboot, so it is written in full on every start. What the words enable was found out on the camera with the
 * aiprobe probe in silence, one at a time (2026-12-28): 2 — noise reduction (background -52 -> -73 dBFS), 3 — AGC (background -52 -> -33),
 * 7 — low-pass filter (-52 -> -69, removes the hum). Words 0 and 1 change nothing in silence; stock enables them
 * together with the others, so this is echo cancellation — a conclusion by elimination, not verified directly.
 */
static const int16_t algo_stock[ALGO_LEN / 2] = {
    1, 2, 1, 1, 0, 0, 0, 4, 0, 0, 40, 100, 165, 4, 10746, 4, 1, 1500, 5638, 3000, 12300, 1, 1, 5, 10, 24, 324,
    324, 324, 324, 324, 324, 524, 524, 3, 0, 16240, 10240, 0, 30, 20, 13, 20, 1, 1, 24, 10000, 8192, 0, 5154,
    42, 32, 32, 0, 0, 0, 107, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 6, 10, 6, 0, 0, 0, 0, 0, 1, 10000,
    2, 2, 1, 20, 1000, 100, 3
};

static int ai_algo(const struct hal_audio_cfg *c)
{
    uint32_t b[5 + (ALGO_LEN + 3) / 4] = { AC_ALGO, 0, ALGO_SET, 1 /* capture */, ALGO_LEN };
    int16_t *w = (int16_t *)(b + 5);

    memcpy(w, algo_stock, sizeof(algo_stock));
    if (!c->aec)
        w[0] = w[1] = 0;
    if (!c->ans)
        w[2] = 0;
    if (!c->agc)
        w[3] = 0;
    return rpc("AI_Set_Algo_Param", b, 5 * 4 + ALGO_LEN, 5 * 4 + ALGO_LEN);
}

static int mic_set(void)
{
    return rpc1("AI_MICIN_SetVol", AC_AI_MICIN, 2) || rpc1("AI_SetVol", AC_AI_VOL, (uint32_t)A.ai_vol) ? -1 : 0;
}

int hal_ao_start(const struct hal_audio_cfg *c)
{
    int rc = -1;

    if (!c || c->channels != 1 || (c->rate != 8000 && c->rate != 16000)) {
        alog("ao: only mono 8000 or 16000 Hz");
        return -1;
    }
    pthread_mutex_lock(&A.mtx);
    if (A.on) {
        alog("ao: already started");
        goto out;
    }
    if (bus_open())
        goto out;
    if (A.ai_on) {                              /* output is already enabled together with capture */
        if (A.ao_rate != c->rate && (sync_start(A.ai_rate, c->rate) || mic_set()))
            goto out;
    } else {
        rpc1("AO_Disable", AC_AO_DISABLE, 0);   /* as stock: before configuring, the result does not matter */
        if (io_config(IO_SPK_OUT, c->rate, A.volume) || rpc1("AO_Enable", AC_AO_ENABLE, 0))
            goto out;
        A.ao_rate = c->rate;
    }
    A.on = 1;
    A.carry_len = 0;
    if (volume_set(A.volume) || amp(1)) {
        A.on = 0;
        amp(0);
        if (!A.ai_on)
            rpc1("AO_Disable", AC_AO_DISABLE, 0);
        goto out;
    }
    rc = 0;
out:
    pthread_mutex_unlock(&A.mtx);
    return rc;
}

void hal_ao_stop(void)
{
    pthread_mutex_lock(&A.mtx);
    amp(0);                                     /* amplifier first: otherwise switching the codec off clicks. And without
                                                 * start: before the first sound output has not been configured by anyone */
    if (A.fd >= 0 && A.on && !A.ai_on)
        rpc1("AO_Disable", AC_AO_DISABLE, 0);
    A.on = 0;
    A.carry_len = 0;
    pthread_mutex_unlock(&A.mtx);
}

/* S16 mono. Only whole frames of 320 samples go to the ARC — stock never sent any others; the remainder waits
 * for the next call or hal_ao_drain. */
int hal_ao_send(const void *data, unsigned len)
{
    const uint8_t *p = data;
    int rc = -1;

    pthread_mutex_lock(&A.mtx);
    if (!A.on)
        goto out;
    while (len) {
        unsigned n = FRAME - A.carry_len;

        if (!A.carry_len && len >= FRAME) {
            if (frame_send(p, FRAME))
                goto out;
            p += FRAME;
            len -= FRAME;
            continue;
        }
        if (n > len)
            n = len;
        memcpy(A.carry + A.carry_len, p, n);
        A.carry_len += n;
        p += n;
        len -= n;
        if (A.carry_len == FRAME) {
            A.carry_len = 0;
            if (frame_send(A.carry, FRAME))
                goto out;
        }
    }
    rc = 0;
out:
    pthread_mutex_unlock(&A.mtx);
    return rc;
}

int hal_ao_volume(int percent)
{
    int rc = 0;

    pthread_mutex_lock(&A.mtx);
    if (A.on)
        rc = volume_set(percent);
    else
        A.volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;     /* will apply at start */
    pthread_mutex_unlock(&A.mtx);
    return rc;
}

int hal_ao_drain(void)
{
    int rc = -1;

    pthread_mutex_lock(&A.mtx);
    if (!A.on)
        goto out;
    if (A.carry_len) {
        memset(A.carry + A.carry_len, 0, FRAME - A.carry_len);
        A.carry_len = 0;
        if (frame_send(A.carry, FRAME))
            goto out;
    }
    rc = rpc1("AO_WaitPlayComplete", AC_AO_WAIT, 0);
out:
    pthread_mutex_unlock(&A.mtx);
    return rc;
}

/* ---------- capture ---------- */

int hal_ai_start(const struct hal_audio_cfg *c)
{
    int rc = -1;

    if (!c || c->channels != 1 || c->codec != HAL_ACODEC_PCM || (c->rate != 8000 && c->rate != 16000)) {
        alog("ai: only PCM mono 8000 or 16000 Hz");
        return -1;
    }
    pthread_mutex_lock(&A.mtx);
    if (A.ai_on) {
        alog("ai: already started");
        goto out;
    }
    A.ai_vol = c->mic_gain < 0 ? 0 : c->mic_gain > MIC_MAX ? MIC_MAX : c->mic_gain;
    if (bus_open() || ai_algo(c) || sync_start(c->rate, A.on ? A.ao_rate : 16000))
        goto out;
    A.ai_on = 1;
    if (mic_set() || (A.on && volume_set(A.volume))) {
        A.ai_on = 0;
        rpc1("AI_Disable", AC_AI_DISABLE, 0);
        goto out;
    }
    rc = 0;
out:
    pthread_mutex_unlock(&A.mtx);
    return rc;
}

void hal_ai_stop(void)
{
    pthread_mutex_lock(&A.mtx);
    if (A.ai_on) {
        rpc1("AI_Disable", AC_AI_DISABLE, 0);
        if (!A.on)
            rpc1("AO_Disable", AC_AO_DISABLE, 0);
        A.ai_on = 0;
    }
    pthread_mutex_unlock(&A.mtx);
}

int hal_ai_gain(int g)
{
    int rc;

    pthread_mutex_lock(&A.mtx);
    A.ai_vol = g < 0 ? 0 : g > MIC_MAX ? MIC_MAX : g;
    rc = A.ai_on ? mic_set() : 0;
    pthread_mutex_unlock(&A.mtx);
    return rc;
}

/* The timestamp is the frame start, us from the same clock as video (PTS_NOW in /proc/driver/vpu); it runs ahead of
 * CLOCK_MONOTONIC by ~3.2 s. Without A.mtx: the command waits for a frame (20-40 ms), audio output must not wait for it. The frame is copied at once:
 * how long the ARC keeps it is unknown, stock copies the same way. */
int hal_ai_get(const void **data, unsigned *len, uint64_t *pts_us, int timeout_ms)
{
    static int16_t frame[2048];
    uint32_t b[6] = { AC_AI_GET, 0, 0, 0, 0, 0 };
    uint32_t off;

    (void)timeout_ms;                           /* the timeout is set by the driver */
    if (!A.ai_on || rpc("AI_GetFrame", b, 8, sizeof(b)))
        return -1;
    off = b[3] - A.phys;
    if (!b[2])
        return 0;
    if (b[2] > sizeof(frame) || off >= A.map_len || b[2] > A.map_len - off) {
        alog("AI_GetFrame: bad frame: phys 0x%08x len %u", (unsigned)b[3], (unsigned)b[2]);
        return -1;
    }
    memcpy(frame, A.map + off, b[2]);
    *data = frame;
    *len = b[2];
    *pts_us = (uint64_t)b[5] << 32 | b[4];
    return 1;
}

void hal_ai_release(void) {}
