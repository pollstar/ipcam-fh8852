/*
 * aiprobe.c — microphone check (capture in hal_audio.c) on a live camera, without vrec. hal_audio.c is included here
 * as a whole: the probe also needs its internal commands — gain and ARC algorithm parameters.
 *
 *   custom/tools/build.sh aiprobe
 *   ssh st426 'cat > /tmp/aiprobe && chmod +x /tmp/aiprobe' < custom/app/out/build/aiprobe
 *
 *   aiprobe [key=value ...]
 *     rate=16000  sec=3  vol=18 (0..31)  micin=2  out=FILE (raw S16LE)
 *     tone=0      Hz: play a tone through the speaker while recording (echo)   spk=80 its volume
 *     talk=0|1    1 — write the stock algorithm parameters (g_ses_talk_param)
 *     w<N>=<V>    word N of the parameter table = V (after talk)
 *     show=1      print the table the probe will write (without talk and w — the one the ARC holds)
 * For every second: RMS level and peak, dBFS, DC component; at the end — pace and timestamps.
 */
#include <math.h>
#include <stdlib.h>
#include <time.h>

#include "../hal/hal_audio.c"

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

static int algo(int16_t *w, uint32_t op)
{
    uint32_t b[5 + (ALGO_LEN + 3) / 4] = { AC_ALGO, 0, op, 1, ALGO_LEN };

    memcpy(b + 5, w, ALGO_LEN);
    if (rpc("AI_Algo_Param", b, 20 + ALGO_LEN, 20 + ALGO_LEN))
        return -1;
    memcpy(w, b + 5, ALGO_LEN);
    return 0;
}

static volatile int done;
static int tone_hz;
static void *tone(void *arg)
{
    struct hal_audio_cfg c = { .rate = 16000, .channels = 1 };
    int16_t b[PERIOD];
    long i = 0;

    if (hal_ao_start(&c))
        return NULL;
    while (!done) {
        for (int k = 0; k < PERIOD; k++, i++)
            b[k] = (int16_t)(12000 * sin(2 * M_PI * tone_hz * i / 16000.0));
        if (hal_ao_send(b, sizeof(b)))
            break;
    }
    hal_ao_stop();
    return NULL;
}

int main(int argc, char **argv)
{
    int rate = 16000, sec = 3, vol = 18, micin = 2, spk = 80, talk = 0, show = 0, set = 0, rc = 0, frames = 0;
    int16_t w[ALGO_LEN / 2];
    struct { int n, v; } ow[32];
    int now_n = 0;
    const char *out = NULL;
    FILE *f = NULL;
    pthread_t th;
    double t0, t = 0, first = 0, sum = 0, dc = 0;
    uint64_t p0 = 0, p = 0, plast = 0;
    long n = 0, total = 0, gap = 0;
    int peak = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    for (int i = 1; i < argc; i++) {
        int a, v;

        if (sscanf(argv[i], "w%d=%d", &a, &v) == 2 && a >= 0 && a < ALGO_LEN / 2 && now_n < 32) {
            ow[now_n].n = a;
            ow[now_n++].v = v;
        } else if (sscanf(argv[i], "rate=%d", &rate) == 1 || sscanf(argv[i], "sec=%d", &sec) == 1 ||
                   sscanf(argv[i], "vol=%d", &vol) == 1 || sscanf(argv[i], "micin=%d", &micin) == 1 ||
                   sscanf(argv[i], "tone=%d", &tone_hz) == 1 || sscanf(argv[i], "spk=%d", &spk) == 1 ||
                   sscanf(argv[i], "talk=%d", &talk) == 1 || sscanf(argv[i], "show=%d", &show) == 1) {
            ;
        } else if (!strncmp(argv[i], "out=", 4)) {
            out = argv[i] + 4;
        } else {
            fprintf(stderr, "aiprobe: %s? See aiprobe.c\n", argv[i]);
            return 2;
        }
    }
    if (bus_open())
        return 1;
    memset(w, 0, sizeof(w));
    if (algo(w, ALGO_GET))
        return 1;
    if (talk)
        memcpy(w, algo_stock, sizeof(w));
    for (int i = 0; i < now_n; i++)
        w[ow[i].n] = (int16_t)ow[i].v;
    if (show) {
        int16_t old[ALGO_LEN / 2];

        memcpy(old, w, sizeof(w));
        for (int i = 0; i < ALGO_LEN / 2; i++)
            printf("%d%c", old[i], i % 16 == 15 ? '\n' : ' ');
        printf("\n");
    }
    A.volume = spk;
    {
        struct hal_audio_cfg c = { .rate = rate, .channels = 1, .codec = HAL_ACODEC_PCM, .mic_gain = vol };

        if (hal_ai_start(&c))
            return 1;
        set = talk || now_n;            /* hal_ai_start writes the table itself: ours goes after it */
        if ((set && algo(w, ALGO_SET)) || rpc1("AI_MICIN_SetVol", AC_AI_MICIN, (uint32_t)micin))
            return 1;
    }
    if (out)
        f = fopen(out, "wb");
    if (tone_hz)
        pthread_create(&th, NULL, tone, NULL);
    t0 = now();
    while (now() - t0 < sec) {
        const void *d;
        const int16_t *s;
        unsigned len;

        rc = hal_ai_get(&d, &len, &p, 200);
        t = now();
        if (rc < 0)
            break;
        if (!rc)
            continue;
        if (!frames++) {
            printf("first frame %.0f ms after start, %u bytes, pts %llu us, monotonic %.0f us (pts - now %.0f us)\n",
                   (t - t0) * 1e3, len, (unsigned long long)p, t * 1e6, (double)p - t * 1e6);
            p0 = p;
            first = t;
        } else if ((long)(p - plast) > gap) {
            gap = (long)(p - plast);
        }
        plast = p;
        if (f)
            fwrite(d, 1, len, f);
        s = d;
        for (unsigned i = 0; i < len / 2; i++) {
            int a = s[i] < 0 ? -s[i] : s[i];

            sum += (double)s[i] * s[i];
            dc += s[i];
            if (a > peak)
                peak = a;
        }
        n += len / 2;
        total += len / 2;
        if (n >= rate) {
            printf("rms %.1f peak %.1f dBFS, dc %.0f\n", 20 * log10(sqrt(sum / n) / 32768 + 1e-9),
                   20 * log10(peak / 32768.0 + 1e-9), dc / n);
            sum = dc = 0;
            n = peak = 0;
        }
    }
    done = 1;
    if (tone_hz)
        pthread_join(th, NULL);
    hal_ai_stop();
    if (f)
        fclose(f);
    if (frames > 1)
        printf("%d frames, %ld samples in %.3f s = %.0f Hz; pts span %.3f s, max step %ld us; end pts - now %.0f us\n",
               frames, total, t - first, (total - total / frames) / (t - first), (plast - p0) / 1e6, gap,
               (double)plast - t * 1e6);
    return rc < 0;
}
