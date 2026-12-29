/*
 * firstframe.c — video pipeline probe: checks on a live camera what reverse engineering cannot give.
 *
 * Why it exists. Analysing libdsp.so (doc/fullhan-api.md) gave structure sizes and ioctl numbers,
 * but gave NEITHER signatures NOR an unambiguous "field name → offset" mapping: the names in ipcam
 * are stored alphabetically (the compiler's string pool). This can only be checked by experiment: call and
 * see what the driver answers. Several signatures have already been corrected this way —
 * see "What the probe found" in doc/fullhan-api.md.
 *
 * The probe configures NOTHING permanently and does not touch the SD card: allocated video memory
 * is freed by the kernel when the process exits (checked: after the work /proc/driver/vmm shows
 * used=0 again). Run it on a camera where the stock ipcam is not running (it holds the hardware);
 * we don't have it running anyway, see doc/stock-firmware.md.
 *
 * Built as a separate target, not part of the application (it has its own main()):
 *   custom/tools/build.sh firstframe
 *   custom/tools/probe_run.sh            upload to the camera and run
 *
 * Exit code: 0 — all steps passed, 1 — something failed (details in the output).
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

/* ---------------------------------------------------------------------------
 * SDK prototypes.
 *
 * The vendor has no VENC/VPSS headers (openfullhan has only sensors and ISP), so
 * we declare exactly what we call. The signatures were taken from the code and checked on the camera.
 */
extern int FH_SYS_Init_Pre(void);
extern int FH_SYS_Init(void);
extern int FH_SYS_Init_Post(void);

/* buffer_malloc_withname(out, size, align, name) — this is how the SDK itself calls it in _VENC_SysInit.
 * out is three words: [0] physical address, [1] virtual, [2] size.
 * CHECKED on the camera: returns paddr=0xa2580000 (the start of mmz, doc/stock-firmware.md → "Memory map")
 * and a working vaddr. This is the main way to video memory; FH_SYS_VmmAllocEx takes TWO
 * name strings (name1, name2) — visible both from the code and from the kernel:
 *   mmb_alloc(probe, 65536, 0x00000008, 0, test-64k) failed!
 * — so for simplicity we use the wrapper with one name. */
extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
                                  const char *name);

/* encoder ioctls, /dev/enc. Sizes come from the number: (cmd>>16)&0x3fff by the _IOWR rules.
 *
 * NOTE about the heuristic table doc/fh_ioctl.txt: its header honestly says
 * "may contain garbage", and this is exactly that case. For nr=1 it lists 0xc0045401 (4 bytes),
 * while the real GET_SYS_SIZE is 0xc0085401 (8 bytes). Because of this single digit the whole pipeline
 * looked "version-incompatible" until we checked against the protocol (fullhan-api.md →
 * "The VENC blocker is removed"). Check a number from the table against the code of the calling function. */
#define T_SET_SYS_ADDR  0xc00c5400u /* 12 b: {phys, 0, size} — give the driver the system memory */
#define T_GET_SYS_SIZE  0xc0085401u /* 8 b:  {size, cached} — how much memory the encoder needs */
#define T_QUERY_CHN_MEM 0xc0145402u /* 20 b: {chan, <out>, w, h, codec} — channel memory */
#define T_CREATE_CHN    0xc01c5403u /* 28 b: {chan, phys, virt, size, w, h, codec} */
#define T_SET_CHN_CONFIG 0xc0485405u /* 72 b: channel setup; without it the channel does not encode */
#define T_SET_RC_ATTR    0xc06c540cu /* 108 b: channel + 26 words of the bitrate structure */
#define T_START_RECV     0xc0045407u /* 4 b: &chan — start receiving pictures */

/* codec in driver structures: 0 = H.264, 1 = H.265. This is NOT the enc_type bit mask
 * (0x14/0x28) — that one lives a level above, in the library, and routes the call to devices. */
#define CODEC_H264    0u
#define CODEC_H265    1u

static int fails;

static void step(const char *what, int rc)
{
    if (rc == 0) {
        printf("  ok    %s\n", what);
    } else {
        printf("  СБОЙ  %s: rc=%d (0x%08x)\n", what, rc, (unsigned)rc);
        fails++;
    }
}

/*
 * SDK/driver error codes are NOT the ones in dsp/fh_common.h: there they are marked as
 * "此错误号无效，已经弃用" (obsolete). The real code is a packed word:
 *   0x81024087
 *     ^^       0xa0/0xa1 — returned by the library, 0x81 — returned by the driver (ioctl)
 *       ^^     module (0x02 — VENC, 0x09 — VPSS, 0x0e — ...)
 *         ^^^^ the error itself
 * The low bytes were worked out by experiment (see the answer map in doc/fullhan-api.md):
 *   0x06 — parameter null/garbage, 0x0f — channel not created, 0x0c — parameter of the wrong kind.
 */
static const char *errwho(int rc)
{
    switch (((unsigned)rc >> 24) & 0xff) {
    case 0x81: return "драйвер";
    case 0xa0: case 0xa1: return "библиотека";
    default:   return "?";
    }
}

/* ---------------------------------------------------------------------------
 * 1. MPP initialisation.
 *
 * Order from the analysis: Init_Pre opens the devices (by access(): /dev/vpu, /dev/enc,
 * /dev/bgm, /dev/jpeg — whatever is missing is skipped) and, if there is no /dev/vpu — and on this board
 * there isn't one, there are enc/isp/jpeg/bgm — brings up VPSS memory via FH_VPSS_SysInitMem.
 * Init_Post brings up VENC memory via FH_VENC_SysInitMem → _VENC_SysInit.
 */
static void init_mpp(void)
{
    printf("\n== 1. Инициализация MPP\n");
    step("FH_SYS_Init_Pre",  FH_SYS_Init_Pre());
    step("FH_SYS_Init",      FH_SYS_Init());

    int rc = FH_SYS_Init_Post();
    if (rc == 0) {
        printf("  ok    FH_SYS_Init_Post\n");
    } else {
        /* As expected: the library (2021 build) sends the 4-byte variant of GET_SYS_SIZE,
         * while our driver wants 8 bytes {size, cached} — hence 0x81024087 and in the kernel
         * [VENC]hhe_sys_init: [INVALID_PARAM]sys-mem=null. The driver itself is fine:
         * steps 2 and 3 pass completely if the ioctl is called with the correct number.
         * So we give the encoder its system memory ourselves, bypassing Init_Post. */
        printf("  ожидаемо  FH_SYS_Init_Post: rc=0x%08x (%s) — библиотека шлёт GET_SYS_SIZE\n"
               "            4 байтами, драйверу нужно 8; инициализируем кодер сами (шаг 2)\n",
               (unsigned)rc, errwho(rc));
    }
}

/* ---------------------------------------------------------------------------
 * 2. Encoder system memory: GET_SYS_SIZE -> allocate -> SET_SYS_ADDR.
 *
 * These are the same three steps _VENC_SysInit makes, but with the correct ioctl number.
 * The layouts are taken from a third-party analysis of the same SoC (pavliha/fh8852v201-dump,
 * VENC_PROTOCOL_V201.md, decompilation of ipcam) and checked here with our own call:
 * that repository has no licence, so we don't take code from it — we only compare.
 *
 * Returns the system memory size, or 0 on failure.
 */
static uint32_t venc_sys_init(int fd)
{
    printf("\n== 2. Системная память кодера\n");

    uint32_t sys[2] = { 0, 0 };                 /* {size, cached} */
    int rc = ioctl(fd, T_GET_SYS_SIZE, sys);
    if (rc != 0) {
        printf("  СБОЙ  GET_SYS_SIZE: rc=0x%08x (%s)\n", (unsigned)rc, errwho(rc));
        fails++;
        return 0;
    }
    printf("  ok    GET_SYS_SIZE: %u байт (%.2f МиБ), cached=%u\n",
           sys[0], sys[0] / 1048576.0, sys[1]);

    uint32_t mem[3] = { 0, 0, 0 };              /* {paddr, vaddr, size} */
    if (buffer_malloc_withname(mem, sys[0], 8, "venc-sys") != 0) {
        printf("  СБОЙ  buffer_malloc_withname(%u)\n", sys[0]);
        fails++;
        return 0;
    }
    printf("  ok    выделено: phys=0x%08x virt=0x%08x\n", mem[0], mem[1]);

    uint32_t arg[3] = { mem[0], 0, sys[0] };    /* {phys, 0, size} */
    rc = ioctl(fd, T_SET_SYS_ADDR, arg);
    if (rc != 0) {
        printf("  СБОЙ  SET_SYS_ADDR: rc=0x%08x (%s)\n", (unsigned)rc, errwho(rc));
        fails++;
        return 0;
    }
    printf("  ok    SET_SYS_ADDR\n");
    return sys[0];
}

/* ---------------------------------------------------------------------------
 * 3. How much memory a channel asks for — and whether 1440p fits into mmz.
 *
 * This is exactly the question of stage 4.3. Channel memory is computed BEFORE the channel is created, so
 * all variants can be measured at once without breaking anything.
 */
static const struct { const char *name; uint32_t w, h; } frames[] = {
    { "2560x1440 (основной поток стока)", 2560, 1440 },
    { "1920x1080 (запасной вариант)",     1920, 1080 },
    { "640x480   (второй поток стока)",    640,  480 },
};

/* Returns the channel memory size, 0 if the driver refused. */
static uint32_t query_chn_mem(int fd, uint32_t w, uint32_t h, uint32_t codec)
{
    uint32_t b[5];
    memset(b, 0, sizeof b);
    b[0] = 0;                                   /* chan */
    b[2] = w;
    b[3] = h;
    b[4] = codec;
    if (ioctl(fd, T_QUERY_CHN_MEM, b) != 0)
        return 0;
    return b[1];                                /* the answer is in the SECOND word */
}

static void measure_memory(int fd, uint32_t sysmem)
{
    const uint32_t mmz = 26624u * 1024u;        /* doc/stock-firmware.md → "Memory map" */

    printf("\n== 3. Память каналов кодера (mmz = %.0f МиБ, системная = %.2f МиБ)\n",
           mmz / 1048576.0, sysmem / 1048576.0);
    printf("   %s\n", "кадр / H.264 / H.265  (printf считает байты, а не буквы —");
    printf("   %s\n", "кириллица в UTF-8 двухбайтовая, поэтому столбцы не выравниваем)");

    uint32_t main264 = 0, sub264 = 0;
    for (unsigned i = 0; i < sizeof frames / sizeof frames[0]; i++) {
        uint32_t a = query_chn_mem(fd, frames[i].w, frames[i].h, CODEC_H264);
        uint32_t b = query_chn_mem(fd, frames[i].w, frames[i].h, CODEC_H265);
        if (a == 0 || b == 0) {
            printf("   %s: драйвер отказал\n", frames[i].name);
            fails++;
            continue;
        }
        printf("   %s: H.264 %.2f МиБ, H.265 %.2f МиБ\n", frames[i].name,
               a / 1048576.0, b / 1048576.0);
        if (i == 0) main264 = a;
        if (i == 2) sub264 = a;
    }

    if (main264 && sub264) {
        uint32_t used = sysmem + main264 + sub264;
        printf("\n   Два потока как у стока (1440p + 480p, H.264): %.2f из %.0f МиБ, "
               "остаток %.2f МиБ\n", used / 1048576.0, mmz / 1048576.0,
               (mmz - used) / 1048576.0);
        printf("   %s\n", used < mmz
               ? "1440p влезает: понижать разрешение и пересчитывать mem=/mmz= не нужно."
               : "НЕ влезает: понижать разрешение либо пересчитывать mem=/mmz=.");
    }
}

/* ---------------------------------------------------------------------------
 * 4. Create an encoder channel. The probe goes no further than this: creating a channel
 * already proves that the VENC pipeline answers us and the layouts are correct.
 */
static void create_chn(int fd)
{
    const uint32_t W = 2560, H = 1440, CHAN = 0;

    printf("\n== 4. Создание канала H.264 %ux%u\n", W, H);

    uint32_t need = query_chn_mem(fd, W, H, CODEC_H264);
    if (need == 0) {
        printf("  СБОЙ  QUERY_CHN_MEM\n");
        fails++;
        return;
    }

    uint32_t mem[3] = { 0, 0, 0 };
    if (buffer_malloc_withname(mem, need, 8, "venc-ch0") != 0) {
        printf("  СБОЙ  buffer_malloc_withname(%u)\n", need);
        fails++;
        return;
    }
    printf("  ok    память канала: %.2f МиБ, phys=0x%08x virt=0x%08x\n",
           need / 1048576.0, mem[0], mem[1]);

    uint32_t c[7] = { CHAN, mem[0], mem[1], need, W, H, CODEC_H264 };
    int rc = ioctl(fd, T_CREATE_CHN, c);
    if (rc != 0) {
        printf("  СБОЙ  CREATE_CHN: rc=0x%08x (%s)\n", (unsigned)rc, errwho(rc));
        fails++;
        return;
    }
    printf("  ok    CREATE_CHN — канал создан\n");

    /* SET_CHN_CONFIG, 72 bytes = 18 words. Without it the channel neither encodes nor binds.
     * Field ranges were found by trying values, the names come from driver messages in dmesg:
     *   codec  — a MASK here (4 = H.264, 8 = H.265), not 0/1 as in CREATE_CHN;
     *   profile — only 66/77/100 for H.264 ([H264]profile(N) not support!);
     *   frame time (upper 16 bits of word 9) — must be != 0 (need:[1~65535]). */
    uint32_t cfg[18];
    memset(cfg, 0, sizeof cfg);
    cfg[0] = CHAN;
    cfg[1] = 4;                      /* H.264 mask */
    cfg[2] = W;  cfg[3] = H;
    cfg[4] = W;  cfg[5] = H;
    cfg[6] = 25;                     /* gop, non-zero */
    cfg[7] = 66;                     /* profile baseline */
    cfg[8] = 35;                     /* init qp, < 52 */
    cfg[9] = 25u | (1u << 16);       /* fps | frame time << 16 */
    rc = ioctl(fd, T_SET_CHN_CONFIG, cfg);
    if (rc != 0) {
        printf("  СБОЙ  SET_CHN_CONFIG: rc=0x%08x (%s)\n", (unsigned)rc, errwho(rc));
        fails++;
        return;
    }
    printf("  ok    SET_CHN_CONFIG\n");

    /* SET_RC_ATTR, 108 bytes = 27 words (the channel first, then 26 words of the structure).
     * On THIS chip only hw_rc_type = 2 works — the others 0..6 give 0x81024003.
     * Word 12 is max_delay, the driver requires 1..60 ([INVALID_PARAM]max_delay:0,need:[1~60]).
     * This differs from the layout from the analysis of the 2024 firmware, where word 12 is min_qp:
     * that is a different build, so it has to be checked on your own hardware. */
    uint32_t rcattr[27];
    memset(rcattr, 0, sizeof rcattr);
    rcattr[0]  = CHAN;
    rcattr[1]  = 2;                  /* hw_rc_type: the only supported one */
    rcattr[3]  = 1024;               /* bitrate, kbit/s */
    rcattr[7]  = 25;                 /* framerate_num */
    rcattr[8]  = 1;                  /* framerate_den */
    rcattr[9]  = 25;                 /* gop */
    rcattr[12] = 25;                 /* max_delay, 1..60 */
    rc = ioctl(fd, T_SET_RC_ATTR, rcattr);
    if (rc != 0) {
        printf("  СБОЙ  SET_RC_ATTR: rc=0x%08x (%s)\n", (unsigned)rc, errwho(rc));
        fails++;
        return;
    }
    printf("  ok    SET_RC_ATTR (CBR 1024 кбит/с, 25 fps)\n");

    uint32_t ch = CHAN;
    rc = ioctl(fd, T_START_RECV, &ch);
    if (rc != 0) {
        printf("  СБОЙ  START_RECV_PIC: rc=0x%08x (%s)\n", (unsigned)rc, errwho(rc));
        fails++;
        return;
    }
    printf("  ok    START_RECV_PIC — кодер настроен и ждёт картинку\n");
    printf("        Кадров пока не будет: на входе нет VPSS. Сенсор жив (Chip ID по I2C\n"
           "        читается), но ISP не запущен — это пункт 4.3, hal_vi_start.\n");
}

/* ---------------------------------------------------------------------------
 * 5. Whether the sensor is alive on the I2C bus.
 *
 * The encoder is configured but there are no frames, because there is no picture at the input. We check that
 * the matter is really in the capture software and not in the hardware: read the cv2003 Chip ID directly.
 * The sensor driver is ours (the SDK doesn't contain it), the tables are in custom/sensor/cv2003_regs.txt.
 */
static void check_sensor(void)
{
    printf("\n== 5. Сенсор cv2003 на /dev/i2c-0 (адрес 0x35)\n");

    int fd = open("/dev/i2c-0", O_RDWR);
    if (fd < 0) {
        printf("  СБОЙ  не открывается /dev/i2c-0\n");
        fails++;
        return;
    }
    ioctl(fd, I2C_TENBIT, 0);
    ioctl(fd, I2C_SLAVE, 0x35);

    /* Chip ID: 0x307a == 0x02 or 0x20, 0x3138 == 0x03 (custom/sensor/cv2003_regs.txt) */
    const uint16_t regs[2] = { 0x307a, 0x3138 };
    uint8_t got[2] = { 0, 0 };
    int ok = 1;
    for (unsigned i = 0; i < 2; i++) {
        uint8_t a[2] = { regs[i] >> 8, regs[i] & 0xff };
        struct i2c_msg m[2] = {
            { .addr = 0x35, .flags = 0,        .len = 2, .buf = a },
            { .addr = 0x35, .flags = I2C_M_RD, .len = 1, .buf = &got[i] },
        };
        struct i2c_rdwr_ioctl_data d = { .msgs = m, .nmsgs = 2 };
        if (ioctl(fd, I2C_RDWR, &d) < 0) ok = 0;
    }
    close(fd);

    if (ok && (got[0] == 0x02 || got[0] == 0x20) && got[1] == 0x03)
        printf("  ok    Chip ID сошёлся: 0x307a=0x%02x, 0x3138=0x%02x — сенсор жив\n",
               got[0], got[1]);
    else {
        printf("  СБОЙ  Chip ID не сошёлся: 0x307a=0x%02x, 0x3138=0x%02x\n", got[0], got[1]);
        fails++;
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);    /* unbuffered: otherwise a crash eats the output */

    printf("== пробник видеотракта ST426-8M (Fullhan FH8852V201)\n");
    printf("   Ничего не настраивает насовсем: память освобождается на выходе.\n");

    init_mpp();
    if (fails) {
        printf("\nMPP не поднялся — дальше идти нет смысла.\n"
               "Проверить: загружены ли модули (lsmod: vmm, media_process, isp, enc)\n"
               "и не держит ли железо другой процесс (ps | grep ipcam).\n");
        return 1;
    }

    int fd = open("/dev/enc", O_RDWR);
    if (fd < 0) {
        printf("\nне открывается /dev/enc — загружен ли enc.ko?\n");
        return 1;
    }

    uint32_t sysmem = venc_sys_init(fd);
    if (sysmem) {
        measure_memory(fd, sysmem);
        create_chn(fd);
    }
    close(fd);

    check_sensor();

    printf("\n== итог: %s\n", fails ? "есть сбои, см. выше" : "все шаги прошли");
    return fails ? 1 : 0;
}
