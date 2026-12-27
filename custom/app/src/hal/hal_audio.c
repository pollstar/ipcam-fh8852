/*
 * hal_audio.c — звук ST426-8M. Вывод на динамик написан по стоковому ipcam; захват — пока заглушки.
 *
 * Последовательность снята чтением кода (doc/stock-architecture.md, 3.8; doc/disasm/c/audio_stock.c) и
 * проверена на камере пробником aoprobe (2026-12-27, 8 кГц): команды проходят, вывод идёт в темпе звука.
 * Звучит чисто (тон и стоковая подсказка, громкость 80); 16 кГц не проверено.
 *
 * КАК ЭТО УСТРОЕНО У СТОКА. Звуком занимается не Linux, а второе ядро — ARC с RT-Thread
 * (rtthread_arc.bin, его грузит xbus_rpc.ko). ALSA и /dev/dsp нет. FH_AC_* в ipcam — тонкие обёртки:
 * каждая складывает запрос и отправляет его на ARC одним ioctl в /dev/rtxbus.
 *
 *   запрос     { u32 ждём_ответа, u16 места_под_ответ, u16 длина_запроса } + тело { u32 команда, s32 итог, ... }
 *              длины считаются от тела; ответ ARC драйвер кладёт поверх тела (xbus_ioctl в xbus_rpc.ko)
 *   команда    0x01000000 | группа << 18 | номер. Группа 1 — под общим замком в драйвере; кадры и
 *              ожидание идут без группы, чтобы долгий вызов не запирал остальные
 *   память     ARC отдаёт физический адрес и размер общей области, её отображают через mmap того же
 *              дескриптора; ХВОСТ области — буфер вывода. Кадр копируют туда и шлют команду с длиной
 *   усилитель  GPIO 26, включён НУЛЁМ (hw.conf: speaker_level=0). Сток держит его включённым только
 *              на время проигрывания
 *
 * Сток играет 8 кГц (умеет ещё 16), моно, S16, кадрами ровно по 320 отсчётов (40 мс). Подсказки
 * в /usr/app/voice/<язык>/ — сырой A-law 8 кГц без заголовка.
 *
 * Номера годятся только для product=WS03T (усилитель) и для стоковой прошивки ARC (команды).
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
#define XBUS_RPC   0x20000000u          /* запрос на ARC */
#define XBUS_ACLK  0x40000000u          /* включить такты кодека: ac_clk, acodec_pclk, acodec_mclk */

#define AC(n)      (0x01040000u | (n))  /* группа 1 */
#define AC_INIT       AC(0x04)          /* { внешний_кодек } -> { физадрес, размер, размер буфера вывода } */
#define AC_SET_CONFIG AC(0x05)
#define AC_AO_ENABLE  AC(0x08)
#define AC_AO_DISABLE AC(0x0a)
#define AC_AO_VOL     AC(0x11)          /* аналоговое усиление выхода: сток ставит 4, при громкости 0 — 0 */
#define AC_AO_DVOL    AC(0x1c)          /* цифровая громкость: сток передаёт 1..100 */
#define AC_ALGO       AC(0x22)          /* { что, AI=1/AO=0, длина } + данные */
#define AC_AO_SEND    0x01008002u       /* { длина, физадрес буфера вывода }; ждёт места в очереди */
#define AC_AO_WAIT    0x01000003u       /* ждёт, пока доиграет */

#define ALGO_GET   0x83u
#define ALGO_SET   0x04u
#define ALGO_LEN   0xea                 /* столько сток читает и пишет */

#define IO_SPK_OUT 2                    /* FH_AC_SPK_OUT; 0 — микрофон */
#define PERIOD     320                  /* отсчётов в кадре: у стока так и для 8, и для 16 кГц */
#define FRAME      (PERIOD * 2)         /* байт */
#define MAP_MAX    (4u << 20)           /* у стока область 0x9000; больше — в ответе мусор */

#define GPIO       "/sys/class/gpio"    /* каталоги называются GPIO<N>, а не gpio<N> */
#define AMP_GPIO   26
#define AMP_ON     0

static struct {
    pthread_mutex_t mtx;
    int fd;
    uint8_t *map;
    size_t map_len;
    uint8_t *ao;                        /* буфер вывода: хвост общей области */
    uint32_t ao_phys, ao_max;
    int on;                             /* вывод включён */
    int volume;
    uint8_t carry[FRAME];               /* неполный кадр до следующего вызова */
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

/* ---------- запросы на ARC ---------- */

struct xhdr { uint32_t want; uint16_t room, len; };

/*
 * Один запрос. body — тело целиком (команда, итог, параметры), len — его длина, reply — сколько ждём назад.
 * 0 — выполнено; иначе в логе код: 0x804f.... — транспорт (0x804f0006 — ARC не ответил), 0x8013.... — звук.
 * Это не errno, strerror к ним не применять.
 */
static int rpc(const char *what, uint32_t *body, unsigned len, unsigned reply)
{
    union { struct xhdr h; uint32_t w[2 + 7 + (ALGO_LEN + 3) / 4]; } m;
    uint32_t cmd = body[0];
    int rc;

    if (len > sizeof(m) - sizeof(m.h))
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
    memcpy(body, m.w + 2, reply > len ? len : reply);
    return 0;
}

/* Команда с одним словом: туда параметр, оттуда значение. */
static int rpc1(const char *what, uint32_t cmd, uint32_t arg)
{
    uint32_t b[3] = { cmd, 0, arg };

    return rpc(what, b, sizeof(b), sizeof(b));
}

/*
 * Сток сразу после FH_AC_Init читает параметры обработки вывода, обнуляет в них 16-битное поле по
 * смещению 6 и пишет обратно. Что это за поле, не выяснено (похоже на выключатель одного из
 * алгоритмов); повторяем как есть. Неудача звук не отменяет.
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

/* Открыть шину и получить общую память. Один раз на процесс, как FH_AC_Init: обратно не закрываем —
 * последнее закрытие /dev/rtxbus драйвер сам сообщает на ARC, и что тот при этом сбрасывает, неизвестно. */
static int bus_open(void)
{
    uint32_t b[6] = { AC_INIT, 0, 0 /* встроенный кодек */, 0, 0, 0 };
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
    /* b[3] физадрес, b[4] размер области, b[5] размер буфера вывода в её конце */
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

/* ---------- усилитель ---------- */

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

/* Первое обращение заодно делает вывод выходом; "high"/"low" задают направление и уровень разом, без щелчка. */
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

/* ---------- вывод ---------- */

static int volume_set(int percent)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    A.volume = percent;
    /* как p_audio_output_set_volume: ноль — это аналоговое 0 и цифровое 1, иначе аналоговое 4 */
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

int hal_ao_start(const struct hal_audio_cfg *c)
{
    uint32_t cfg[2 + 8];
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
    rpc1("AO_Disable", AC_AO_DISABLE, 0);       /* как сток: перед настройкой, итог не важен */
    cfg[0] = AC_SET_CONFIG;
    cfg[2] = IO_SPK_OUT;
    cfg[3] = (uint32_t)c->rate;
    cfg[4] = 16;                                /* бит */
    cfg[5] = 0;                                 /* кодирование: PCM */
    cfg[6] = 1;                                 /* маска каналов */
    cfg[7] = PERIOD;
    cfg[8] = (uint32_t)A.volume;
    cfg[9] = 4;                                 /* хвост FH_AC_Set_Config_Ext, у стока всегда 4 */
    if (rpc("AC_Set_Config", cfg, sizeof(cfg), 8) || rpc1("AO_Enable", AC_AO_ENABLE, 0))
        goto out;
    A.on = 1;
    A.carry_len = 0;
    if (volume_set(A.volume) || amp(1)) {
        A.on = 0;
        amp(0);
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
    amp(0);                                     /* сначала усилитель: выключение кодека иначе щёлкнет. И без
                                                 * start: до первого звука вывод никем не настроен */
    if (A.fd >= 0 && A.on)
        rpc1("AO_Disable", AC_AO_DISABLE, 0);
    A.on = 0;
    A.carry_len = 0;
    pthread_mutex_unlock(&A.mtx);
}

/* S16 моно. На ARC уходят только целые кадры по 320 отсчётов — других сток не посылал; остаток ждёт
 * следующего вызова или hal_ao_drain. */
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
        A.volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;     /* применится при запуске */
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

/* ---------- захват: не сделан ---------- */
/*
 * Команды те же (разобраны там же): настройка с io_type=0, AI_Enable AC(0x06), кадр — 0x01008000,
 * в ответе длина, физадрес внутри общей области и метка времени. Сток включает захват и вывод
 * разом командой AC(0x21) (AI_AO_SYNC_Enable) — при добавлении захвата hal_ao_start придётся с ней согласовать.
 */

int hal_ai_start(const struct hal_audio_cfg *c) { (void)c; return -1; }
void hal_ai_stop(void) {}

int hal_ai_get(const void **data, unsigned *len, uint64_t *pts_us, int timeout_ms)
{
    (void)data; (void)len; (void)pts_us; (void)timeout_ms;
    return -1;
}

void hal_ai_release(void) {}
