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
 * у нас его и нет, см. README.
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
 * ПРОВЕРЕНО на камере: отдаёт paddr=0xa2580000 (это начало mmz, README → «Карта памяти»)
 * и рабочий vaddr. Это основной путь к видеопамяти; FH_SYS_VmmAllocEx принимает ДВЕ
 * строки имени (name1, name2) — видно и по коду, и по ядру:
 *   mmb_alloc(probe, 65536, 0x00000008, 0, test-64k) failed!
 * — поэтому для простоты пользуемся обёрткой с одним именем. */
extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
                                  const char *name);

/* FH_VENC_QueryChnMem(enc_type, w, h, c, *out) — сигнатура снята с кода (f4b8): r1..r3
 * проходят во внутреннюю функцию как есть, пятый аргумент (sp+40) — указатель на ответ.
 * По enc_type запрос разводится по РАЗНЫМ устройствам: маски 0x14/0x28 → /dev/enc,
 * 0x02/0x01 → /dev/jpeg. Поэтому для JPEG зовём её, а не шлём ioctl самостоятельно. */
extern int FH_VENC_QueryChnMem(uint32_t enc_type, uint32_t w, uint32_t h, uint32_t c,
                               uint32_t *out);

/* ioctl кодера. Номера сняты с кода libdsp.so, размеры — из номера по правилам _IOWR. */
#define T_SYS_INIT    0xc00c5400u   /* _IORW('T',0,12): отдать драйверу память системы */
#define T_QUERY_SYS   0xc0045401u   /* _IORW('T',1,4):  _VENC_QuerySysMem — спросить размер */
#define T_QUERY_CHN   0xc0145402u   /* _IORW('T',2,20): _VENC_QueryChnMem — память канала */

#define ENC_H264      0x04u         /* маски enc_type из FH_VENC_CreateChn: tst #0x14 */
#define ENC_MJPEG     0x02u         /* ... tst #0x02 -> _JPEG_QueryChnMem */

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
        /* Ожидаемо на этой плате: Init_Post идёт через _VENC_QuerySysMem (_IORW('T',1,4)),
         * а наш драйвер этот запрос отклоняет — отвечает 0x81024087 при любом входе и
         * буфер не трогает. В ядре при этом: [VENC]hhe_sys_init: [INVALID_PARAM]sys-mem=null.
         * Память драйвер принимает другим вызовом — шаг 2 это показывает. */
        printf("  ожидаемо  FH_SYS_Init_Post: rc=0x%08x (%s) — этот драйвер не отдаёт\n"
               "            размер через _VENC_QuerySysMem; инициализируем памятью сами\n",
               (unsigned)rc, errwho(rc));
    }
}

/* ---------------------------------------------------------------------------
 * 2. Отдать кодеру память напрямую.
 *
 * _VENC_SysInit делает: QuerySysMem → buffer_malloc_withname("venc-sys") → _IORW('T',0,12).
 * Раз первый шаг не работает, проверяем, что работают остальные два: берём память сами
 * и отдаём драйверу. Раскладка буфера выяснена опытом: [size, paddr, vaddr] —
 * порядок [paddr, vaddr, size] драйвер отвергает с 0x8102400c.
 */
static void venc_sys_init(void)
{
    printf("\n== 2. Инициализация памяти кодера напрямую (_IORW('T',0,12))\n");

    int fd = open("/dev/enc", O_RDWR);
    if (fd < 0) {
        printf("  СБОЙ  open(/dev/enc)\n");
        fails++;
        return;
    }

    uint32_t size = 1024 * 1024;
    uint32_t mem[3] = { 0, 0, 0 };
    int rc = buffer_malloc_withname(mem, size, 8, "venc-sys");
    if (rc != 0) {
        printf("  СБОЙ  buffer_malloc_withname(%u): rc=%d\n", size, rc);
        fails++;
        close(fd);
        return;
    }
    printf("  ok    видеопамять: %u байт, phys=0x%08x virt=0x%08x\n",
           size, mem[0], mem[1]);

    uint32_t arg[3] = { size, mem[0], mem[1] };     /* порядок проверен опытом */
    rc = ioctl(fd, T_SYS_INIT, arg);
    step("ioctl _IORW('T',0,12) [size, paddr, vaddr]", rc);
    if (rc != 0)
        printf("        (%s) — если порядок полей изменится, смотреть _VENC_SysInit\n",
               errwho(rc));

    close(fd);
}

/* ---------------------------------------------------------------------------
 * 3. Сколько памяти просит канал кодера.
 *
 * Это ответ на вопрос этапа 4.3: влезает ли 1440p в mmz=26 МиБ. Память канала считается
 * ДО его создания (_VENC_QueryChnMem), так что проверка дешёвая и ничего не ломает.
 * Этот ioctl на нашем драйвере отвечает OK (в отличие от QuerySysMem).
 *
 * Буфер 20 байт, раскладка по коду _VENC_QueryChnMem: [in, OUT, in, in, in] —
 * результат возвращается во ВТОРОМ слове.
 */
static const struct { const char *name; uint32_t w, h; } frames[] = {
    { "2560x1440 (основной поток стока)", 2560, 1440 },
    { "1920x1080 (запасной вариант)",     1920, 1080 },
    { "640x480   (второй поток стока)",    640,  480 },
};

static void query_chn_mem(void)
{
    printf("\n== 3. Память канала кодера (_IORW('T',2,20), H.264)\n");
    printf("   mmz на этой плате — 26 МиБ; что в него влезет, решается здесь.\n");

    int fd = open("/dev/enc", O_RDWR);
    if (fd < 0) {
        printf("  СБОЙ  open(/dev/enc)\n");
        fails++;
        return;
    }

    for (unsigned i = 0; i < sizeof frames / sizeof frames[0]; i++) {
        uint32_t buf[5];
        memset(buf, 0, sizeof buf);
        /* Какое слово — ширина, какое — высота, ещё предстоит развести; кладём обе
         * и печатаем весь буфер, чтобы увидеть, что драйвер поменял. */
        buf[0] = frames[i].w;
        buf[2] = frames[i].h;
        buf[3] = ENC_H264;               /* enc_type: h264 */

        int rc = ioctl(fd, T_QUERY_CHN, buf);
        if (rc != 0) {
            printf("  %-34s  rc=0x%08x (%s)\n", frames[i].name, (unsigned)rc, errwho(rc));
            fails++;
            continue;
        }
        /* ВНИМАНИЕ: ioctl отвечает 0, а ошибку кладёт в выходное слово — проверять оба.
         * На этом драйвере H.264/H.265 отклоняются (0x81024003), а JPEG отдаёт размер;
         * причина — расхождение версий библиотеки (2021) и драйвера (2022),
         * разбор в doc/fullhan-api.md → «Что упирается в расхождение версий». */
        if (((buf[1] >> 24) & 0xff) == 0x81)
            printf("  %-34s  отклонено: 0x%08x (%s)\n", frames[i].name,
                   buf[1], errwho((int)buf[1]));
        else
            printf("  %-34s  %u байт (%.2f МиБ)\n", frames[i].name,
                   buf[1], buf[1] / 1048576.0);
    }

    /* Для сравнения — аппаратный JPEG на том же кадре. Тут важно звать библиотеку, а не
     * слать ioctl самим: по enc_type она разводит запрос по РАЗНЫМ устройствам
     * (маска 0x02/0x01 → _JPEG_QueryChnMem → /dev/jpeg, а 0x14/0x28 → /dev/enc).
     * JPEG отвечает настоящим размером — значит кадр 1440p железу не велик,
     * и отказ выше относится именно к тракту VENC, а не к разрешению. */
    uint32_t mj = 0;
    if (FH_VENC_QueryChnMem(ENC_MJPEG, 2560, 1440, 0, &mj) == 0
        && ((mj >> 24) & 0xff) != 0x81)
        printf("  для сравнения, mjpeg 2560x1440:     %u байт (%.2f МиБ) — через /dev/jpeg\n",
               mj, mj / 1048576.0);

    close(fd);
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

    venc_sys_init();
    query_chn_mem();

    printf("\n== итог: %s\n", fails ? "есть сбои, см. выше" : "все шаги прошли");
    return fails ? 1 : 0;
}
