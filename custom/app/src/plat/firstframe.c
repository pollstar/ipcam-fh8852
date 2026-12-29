/*
 * firstframe.c — пробник видеотракта: проверяет на живой камере то, чего реверс дать не может.
 *
 * Зачем он есть. Разбор libdsp.so (doc/fullhan-api.md) дал размеры структур и номера ioctl,
 * но НЕ дал ни сигнатур, ни однозначного соответствия «имя поля → смещение»: имена в ipcam
 * лежат по алфавиту (пул строк компилятора). Проверяется это только опытом: вызвать и
 * посмотреть, что ответит драйвер. Несколько сигнатур этим способом уже исправлены —
 * см. «Что выяснено пробником» в doc/fullhan-api.md.
 *
 * Пробник НИЧЕГО не настраивает насовсем и не трогает карту: выделенная видеопамять
 * освобождается ядром на выходе из процесса (проверено: после работы в /proc/driver/vmm
 * снова used=0). Запускать на камере, где не крутится стоковый ipcam (он держит железо);
 * у нас его и нет, см. doc/stock-firmware.md.
 *
 * Собирается отдельной целью, в приложение не входит (свой main()):
 *   custom/tools/build.sh firstframe
 *   custom/tools/probe_run.sh            залить на камеру и запустить
 *
 * Возврат: 0 — все шаги прошли, 1 — что-то не прошло (подробности в выводе).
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
 * Прототипы SDK.
 *
 * Заголовков VENC/VPSS у вендора нет (openfullhan — только сенсоры и ISP), поэтому
 * объявляем ровно то, что вызываем. Сигнатуры сняты с кода и проверены на камере.
 */
extern int FH_SYS_Init_Pre(void);
extern int FH_SYS_Init(void);
extern int FH_SYS_Init_Post(void);

/* buffer_malloc_withname(out, size, align, name) — так её зовёт сам SDK в _VENC_SysInit.
 * out — три слова: [0] физический адрес, [1] виртуальный, [2] размер.
 * ПРОВЕРЕНО на камере: отдаёт paddr=0xa2580000 (это начало mmz, doc/stock-firmware.md → «Карта памяти»)
 * и рабочий vaddr. Это основной путь к видеопамяти; FH_SYS_VmmAllocEx принимает ДВЕ
 * строки имени (name1, name2) — видно и по коду, и по ядру:
 *   mmb_alloc(probe, 65536, 0x00000008, 0, test-64k) failed!
 * — поэтому для простоты пользуемся обёрткой с одним именем. */
extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
                                  const char *name);

/* ioctl кодера, /dev/enc. Размеры — из номера: (cmd>>16)&0x3fff по правилам _IOWR.
 *
 * ВНИМАНИЕ про эвристическую таблицу doc/fh_ioctl.txt: в её шапке честно написано
 * «возможен мусор», и это ровно тот случай. Там для nr=1 стоит 0xc0045401 (4 байта),
 * а настоящий GET_SYS_SIZE — 0xc0085401 (8 байт). Из-за этой одной цифры весь тракт
 * выглядел «несовместимым по версиям», пока не сверили с протоколом (fullhan-api.md →
 * «Блокиратор VENC снят»). Номер из таблицы сверять с кодом вызывающей функции. */
#define T_SET_SYS_ADDR  0xc00c5400u /* 12 б: {phys, 0, size} — отдать драйверу память системы */
#define T_GET_SYS_SIZE  0xc0085401u /* 8 б:  {size, cached} — сколько памяти нужно кодеру */
#define T_QUERY_CHN_MEM 0xc0145402u /* 20 б: {chan, <out>, w, h, codec} — память канала */
#define T_CREATE_CHN    0xc01c5403u /* 28 б: {chan, phys, virt, size, w, h, codec} */
#define T_SET_CHN_CONFIG 0xc0485405u /* 72 б: настройка канала; без неё он не кодирует */
#define T_SET_RC_ATTR    0xc06c540cu /* 108 б: канал + 26 слов структуры битрейта */
#define T_START_RECV     0xc0045407u /* 4 б: &chan — начать приём картинки */

/* codec в структурах драйвера: 0 = H.264, 1 = H.265. Это НЕ битовая маска enc_type
 * (0x14/0x28) — та живёт уровнем выше, в библиотеке, и разводит вызов по устройствам. */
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
 * Коды ошибок SDK/драйвера — НЕ те, что в dsp/fh_common.h: там они помечены как
 * «此错误号无效，已经弃用» (устарели). Настоящий код — упакованное слово:
 *   0x81024087
 *     ^^       0xa0/0xa1 — вернула библиотека, 0x81 — вернул драйвер (ioctl)
 *       ^^     модуль (0x02 — VENC, 0x09 — VPSS, 0x0e — ...)
 *         ^^^^ собственно ошибка
 * Низкие байты разобраны опытом (см. карту ответов в doc/fullhan-api.md):
 *   0x06 — параметр null/мусор, 0x0f — канал не создан, 0x0c — параметр не того вида.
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
 * 1. Инициализация MPP.
 *
 * Порядок из разбора: Init_Pre открывает устройства (по access(): /dev/vpu, /dev/enc,
 * /dev/bgm, /dev/jpeg — чего нет, то пропускается) и, если /dev/vpu нет — а на этой плате
 * его нет, есть enc/isp/jpeg/bgm — поднимает память VPSS через FH_VPSS_SysInitMem.
 * Init_Post поднимает память VENC через FH_VENC_SysInitMem → _VENC_SysInit.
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
        /* Ожидаемо: библиотека (сборка 2021) шлёт 4-байтовый вариант GET_SYS_SIZE,
         * а наш драйвер ждёт 8 байт {size, cached} — отсюда 0x81024087 и в ядре
         * [VENC]hhe_sys_init: [INVALID_PARAM]sys-mem=null. Сам драйвер исправен:
         * шаги 2 и 3 проходят целиком, если звать ioctl правильным номером.
         * Поэтому системную память кодеру отдаём сами, минуя Init_Post. */
        printf("  ожидаемо  FH_SYS_Init_Post: rc=0x%08x (%s) — библиотека шлёт GET_SYS_SIZE\n"
               "            4 байтами, драйверу нужно 8; инициализируем кодер сами (шаг 2)\n",
               (unsigned)rc, errwho(rc));
    }
}

/* ---------------------------------------------------------------------------
 * 2. Системная память кодера: GET_SYS_SIZE -> выделить -> SET_SYS_ADDR.
 *
 * Это те же три шага, что делает _VENC_SysInit, но с правильным номером ioctl.
 * Раскладки взяты из стороннего разбора того же SoC (pavliha/fh8852v201-dump,
 * VENC_PROTOCOL_V201.md, декомпиляция ipcam) и проверены здесь своим вызовом:
 * лицензии у того репозитория нет, поэтому код оттуда не берём — только сверяемся.
 *
 * Возвращает размер системной памяти или 0 при сбое.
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
 * 3. Сколько памяти просит канал — и влезает ли 1440p в mmz.
 *
 * Это и есть вопрос этапа 4.3. Память канала считается ДО его создания, так что
 * померить можно все варианты сразу и ничего не ломая.
 */
static const struct { const char *name; uint32_t w, h; } frames[] = {
    { "2560x1440 (основной поток стока)", 2560, 1440 },
    { "1920x1080 (запасной вариант)",     1920, 1080 },
    { "640x480   (второй поток стока)",    640,  480 },
};

/* Возвращает размер памяти канала, 0 — если драйвер отказал. */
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
    return b[1];                                /* ответ — во ВТОРОМ слове */
}

static void measure_memory(int fd, uint32_t sysmem)
{
    const uint32_t mmz = 26624u * 1024u;        /* doc/stock-firmware.md → «Карта памяти» */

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
 * 4. Создать канал кодера. Дальше этого пробник не идёт: создание канала —
 * уже доказательство, что тракт VENC нам отвечает и раскладки верны.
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

    /* SET_CHN_CONFIG, 72 байта = 18 слов. Без него канал не кодирует и не привязывается.
     * Диапазоны полей сняты перебором, имена — из сообщений драйвера в dmesg:
     *   codec  — здесь МАСКА (4 = H.264, 8 = H.265), не 0/1 как в CREATE_CHN;
     *   profile — только 66/77/100 для H.264 ([H264]profile(N) not support!);
     *   frame time (старшие 16 бит слова 9) — обязан быть != 0 (need:[1~65535]). */
    uint32_t cfg[18];
    memset(cfg, 0, sizeof cfg);
    cfg[0] = CHAN;
    cfg[1] = 4;                      /* маска H.264 */
    cfg[2] = W;  cfg[3] = H;
    cfg[4] = W;  cfg[5] = H;
    cfg[6] = 25;                     /* gop, ненулевой */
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

    /* SET_RC_ATTR, 108 байт = 27 слов (канал первым, дальше 26 слов структуры).
     * На ЭТОМ чипе работает только hw_rc_type = 2 — остальные 0..6 дают 0x81024003.
     * Слово 12 — max_delay, драйвер требует 1..60 ([INVALID_PARAM]max_delay:0,need:[1~60]).
     * Это расходится с раскладкой из разбора прошивки 2024, где в слове 12 стоит min_qp:
     * там другая сборка, поэтому проверять надо на своём железе. */
    uint32_t rcattr[27];
    memset(rcattr, 0, sizeof rcattr);
    rcattr[0]  = CHAN;
    rcattr[1]  = 2;                  /* hw_rc_type: единственный поддержанный */
    rcattr[3]  = 1024;               /* битрейт, кбит/с */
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
 * 5. Жив ли сенсор на шине I2C.
 *
 * Кодер настроен, но кадров нет, потому что на входе нет картинки. Проверяем, что
 * дело именно в софте захвата, а не в железе: читаем Chip ID cv2003 напрямую.
 * Драйвер сенсора — наш (SDK его не содержит), таблицы в custom/sensor/cv2003_regs.txt.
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

    /* Chip ID: 0x307a == 0x02 либо 0x20, 0x3138 == 0x03 (custom/sensor/cv2003_regs.txt) */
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
    setvbuf(stdout, NULL, _IONBF, 0);    /* без буфера: иначе падение съедает вывод */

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
