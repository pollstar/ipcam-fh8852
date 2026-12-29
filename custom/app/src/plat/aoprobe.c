/*
 * aoprobe.c — audio output check (hal_audio.c) on a live camera, without vrec. Built together with hal_audio.c.
 *
 *   custom/tools/build.sh aoprobe
 *   ssh st426 'cat > /tmp/aoprobe && chmod +x /tmp/aoprobe' < custom/app/out/build/aoprobe
 *
 * Go step by step, each next one only if the previous one passed:
 *   aoprobe init                  open the bus, configure and enable output, play nothing.
 *                                 The log must show the shared memory (in stock phys 0xbfff5000, size 0x9000)
 *   aoprobe tone [Hz] [ms] [vol]  tone, by default 1000 Hz, 1000 ms, volume 50
 *   aoprobe alaw FILE [vol]       raw A-law 8 kHz — stock voice prompts: /usr/app/voice/en/online
 *   aoprobe pcm FILE [Hz] [vol]   raw S16LE mono, 8000 (default) or 16000 Hz
 *
 * On a hang look at dmesg: the driver writes "xbus-rpc: ID=<command>,err=<code>".
 */
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "hal/hal_audio.h"

#define CHUNK 320                       /* samples at a time: 40 ms at 8 kHz */

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

void vmsg(const char *tag, const char *fmt, va_list ap)
{
    fprintf(stderr, "[%s] ", tag);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

static double now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static int alaw2lin(unsigned char a)
{
    int t, seg;

    a ^= 0x55;
    t = (a & 0x0f) << 4;
    seg = (a & 0x70) >> 4;
    if (seg == 0)
        t += 8;
    else if (seg == 1)
        t += 0x108;
    else
        t = (t + 0x108) << (seg - 1);
    return (a & 0x80) ? t : -t;
}

static int start(int rate, int vol)
{
    struct hal_audio_cfg c = { .rate = rate, .channels = 1, .codec = HAL_ACODEC_PCM };

    hal_ao_volume(vol);
    return hal_ao_start(&c);
}

static int play_tone(int hz, int ms, int vol)
{
    int16_t b[CHUNK];
    long total = 8000L * ms / 1000, i = 0;
    int rc;

    if (start(8000, vol))
        return -1;
    for (rc = 0; i < total && !stop && !rc; ) {
        for (int k = 0; k < CHUNK; k++, i++) {
            double edge = i < 80 ? i / 80.0 : total - i < 80 ? (total - i) / 80.0 : 1;  /* 10 ms without a click */

            b[k] = i < total ? (int16_t)(16000 * edge * sin(2 * M_PI * hz * i / 8000.0)) : 0;
        }
        rc = hal_ao_send(b, sizeof(b));
    }
    return rc;
}

static int play_file(const char *path, int alaw, int rate, int vol)
{
    unsigned char in[CHUNK * 2];
    int16_t b[CHUNK];
    FILE *f = fopen(path, "rb");
    size_t n;
    int rc = 0;

    if (!f) {
        perror(path);
        return -1;
    }
    if (start(rate, vol)) {
        fclose(f);
        return -1;
    }
    while (!stop && !rc && (n = fread(in, 1, alaw ? CHUNK : sizeof(in), f)) > 0) {
        if (alaw) {
            for (size_t k = 0; k < n; k++)
                b[k] = (int16_t)alaw2lin(in[k]);
            rc = hal_ao_send(b, n * 2);
        } else {
            rc = hal_ao_send(in, n & ~1u);
        }
    }
    fclose(f);
    return rc;
}

int main(int argc, char **argv)
{
    const char *c = argc > 1 ? argv[1] : "";
    double t0 = now();
    int rc;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGHUP, on_sig);
    if (!strcmp(c, "init")) {
        rc = start(8000, 50);
    } else if (!strcmp(c, "tone")) {
        rc = play_tone(argc > 2 ? atoi(argv[2]) : 1000, argc > 3 ? atoi(argv[3]) : 1000,
                       argc > 4 ? atoi(argv[4]) : 50);
    } else if (!strcmp(c, "alaw") && argc > 2) {
        rc = play_file(argv[2], 1, 8000, argc > 3 ? atoi(argv[3]) : 50);
    } else if (!strcmp(c, "pcm") && argc > 2) {
        rc = play_file(argv[2], 0, argc > 3 ? atoi(argv[3]) : 8000, argc > 4 ? atoi(argv[4]) : 50);
    } else {
        fprintf(stderr, "aoprobe init | tone [hz] [ms] [vol] | alaw file [vol] | pcm file [hz] [vol]\n");
        return 2;
    }
    printf("sent in %.2f s\n", now() - t0);     /* close to the duration of the sound — means sending waits for the queue */
    if (!rc && strcmp(c, "init") && !stop)
        rc = hal_ao_drain();
    printf("drained at %.2f s\n", now() - t0);
    hal_ao_stop();
    printf("%s: %s\n", c, rc ? "ERROR" : "ok");
    return rc ? 1 : 0;
}
