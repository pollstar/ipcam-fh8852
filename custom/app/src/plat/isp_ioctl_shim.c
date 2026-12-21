/*
 * isp_ioctl_shim.c — исправляет размеры ioctl, которыми libispcore.so зовёт isp.ko.
 *
 * ЗАЧЕМ. Библиотеки MPP из пакета OpenIPC fullhan-osdrv-fh8852v200 собраны в 2021 году,
 * а модули ядра в нашей камере — 2022-го (V1.1.1 против V1.1.0.P12 в самой библиотеке).
 * За этот год у части структур ISP изменился размер, а размер входит в НОМЕР команды
 * ioctl (биты 16..29 в кодировке _IOC). Номер команды в итоге не совпадает, и драйвер
 * отвечает 0x80094087 — «такой команды не знаю». Из-за одной такой несходимости
 * API_ISP_Init не поднимается совсем.
 *
 * Ровно та же болезнь уже встречалась у кодера: там GET_SYS_SIZE библиотека слала
 * четырьмя байтами вместо восьми, и это выглядело как «несовместимость версий MPP»,
 * пока не сверили номер (см. doc/fullhan-api.md).
 *
 * КАК. Номер команды несёт и размер, и направление, но драйвер сравнивает его целиком,
 * поэтому достаточно подменить размер на тот, который ждёт драйвер: сама структура в
 * памяти при этом не меняется — меняется только число в номере. Безопасно это потому,
 * что драйвер ждёт структуру БОЛЬШЕГО или равного размера везде, где читает из
 * пользовательской памяти (8 против 12 в GET_CHIP_INFO — исключение, там драйвер
 * читает меньше, чем библиотека дала; места в буфере библиотеки хватает тем более).
 * Чтобы не полагаться на это рассуждение, буфер мы в сомнительных случаях расширяем
 * сами — см. таблицу ниже.
 *
 * ПОЧЕМУ ЭТО РАБОТАЕТ. Библиотеки зовут ioctl() через PLT, то есть через таблицу
 * переходов, которую заполняет динамический загрузчик. Символ ioctl из основного
 * бинарника имеет приоритет над libc, поэтому наша функция перехватывает вызовы всех
 * библиотек, не трогая ни одного их байта. Никаких LD_PRELOAD и патчей .so.
 *
 * ЧТО ИМЕННО ПОДМЕНЯЕМ. Список получен сверкой таблицы команд в isp.ko (95 штук) с
 * номерами, которые шлёт libispcore.so, и ПРОВЕРЕН на живом драйвере: для каждой пары
 * вариант библиотеки возвращает 0x80094087, вариант драйвера — 0. Проверку делает
 * пробник viprobe, её вывод — в doc/fullhan-api.md.
 *
 * ВТОРАЯ ЧАСТЬ: VPSS. Там расходится не размер, а сама адресация, и это отдельное
 * правило, а не ещё несколько строк в таблице:
 *
 *   библиотека: тип 'V' (0x56), устройство /dev/media_process
 *   драйвер:    тип 'i' (0x69), устройство /dev/isp, и nr БОЛЬШЕ НА 100
 *
 * Проверено сопоставлением всех команд VPSS из libdsp с таблицей команд isp.ko:
 * правило «тип 'V' -> 'i', nr += 100» сходится для 57 из 62. Пять оставшихся драйвер
 * не знает ни при каком размере (см. vpss_gone[] ниже) — и это не пробел разбора:
 * у них nr выпадает из непрерывных рядов, которые драйвер поддерживает (есть 114 и 116,
 * нет 115; есть 120 и 122, нет 121; есть 175 и 177, нет 176).
 *
 * Имена функций в oops ядра подтвердили адресата независимо: при обращении к этим
 * командам падает `vpu_open_chn` и `vpu_set_chn_attr` **из модуля isp** — то есть
 * обработчики VPSS действительно живут там, а не в media_process.
 *
 * Про устройство. Допущение «fh_sys_open_device откроет /dev/isp, и правки номера хватит»
 * проверку НЕ прошло. После FH_SYS_Init открыты только media_process, enc, jpeg и bgm:
 * /dev/isp не открывается вовсе (у платы нет /dev/vpu, и Init_Pre уходит в ветку
 * FH_VPSS_SysInitMem, минуя открытие ISP). VPSS-команды библиотека шлёт в fd 0 — свою
 * неинициализированную переменную, то есть в stdin; оттого и rc=-1 без кода MPP, и полная
 * тишина в dmesg: до ядра не доходит ничего.
 *
 * Поэтому шим открывает /dev/isp сам и подменяет НЕ только номер команды, но и дескриптор.
 * Открывает лениво, при первой команде VPSS, и держит открытым до конца процесса.
 *
 * Если драйвер вдруг окажется другой сборки, таблица станет неверной — поэтому шим
 * не молчит: о каждой подмене он сообщает один раз (ISP_SHIM_VERBOSE=1 — о каждой).
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <dlfcn.h>

/* Кодировка _IOC: биты 0..7 nr, 8..15 type, 16..29 size, 30..31 направление. */
#define IOC_NR(c)    ( (c)        & 0xff)
#define IOC_TYPE(c)  (((c) >>  8) & 0xff)
#define IOC_SIZE(c)  (((c) >> 16) & 0x3fff)
#define IOC_DIR(c)   (((c) >> 30) & 0x3)
#define IOC_MAKE(dir, type, nr, size) \
    ((unsigned long)(((dir) << 30) | ((type) << 8) | (nr) | ((size) << 16)))

/*
 * Таблица: что шлёт библиотека -> что ждёт драйвер.
 *
 * type у всех 'i' (0x69) — это команды ISP. Размер «нужный» взят из разбора isp.ko
 * (пары movw/movt в isp_ioctl) и подтверждён вызовом на камере.
 *
 * need_bytes — сколько байт драйвер может тронуть. Где он больше, чем даёт библиотека,
 * вызов идёт через наш расширенный буфер: иначе драйвер писал бы за край чужой
 * структуры. Это главная причина, по которой шим не ограничивается правкой номера.
 */
static const struct {
    unsigned long from;      /* номер, который шлёт библиотека */
    unsigned long to;        /* номер, который принимает драйвер */
    unsigned      need_bytes;/* сколько байт нужно драйверу */
    const char   *what;      /* для сообщения */
} fixups[] = {
    { 0x800c6929ul, 0x80086929ul,  8, "GET_CHIP_INFO"        },
    { 0x8010690eul, 0x8014690eul, 20, "VI_STAT/MIRROR"       },
    { 0x802c6926ul, 0x80306926ul, 48, "BUFFER_SIZE_CALC"     },
    { 0x40486940ul, 0x40046940ul,  4, "CHECK_CORE_STATUS"    },
    { 0x4048693ful, 0x4004693ful,  4, "BUFFER_ADDRESS"       },
    { 0x40046936ul, 0xc0086936ul,  8, "CORE_RUN"             },
    { 0x00006941ul, 0x40026941ul,  2, "CLEAR_USER_BUF_INFO"  },
};
#define NFIXUPS (sizeof fixups / sizeof fixups[0])

/*
 * Команды VPSS, которых в нашем драйвере нет ни при каком размере. Перечислены по nr
 * ПОСЛЕ пересчёта (то есть так, как их ждал бы драйвер), чтобы сравнение было прямым.
 *
 * Для них шим ничего не подменяет: пусть вызов уходит как есть и честно отказывает.
 * Подсунуть сюда «похожую» команду было бы хуже молчаливого отказа — драйвер выполнил бы
 * не то, что просили. Зато шим один раз скажет, какая функция осталась без адресата:
 * если какая-то из них окажется нужна для первого кадра, мы узнаем об этом из лога,
 * а не из загадочного поведения.
 *
 * Важно про OpenChn: он в этом списке, и это не мелочь. Открывать канал, видимо, надо
 * как-то иначе — либо это делает другая команда, либо канал открывается побочно.
 * Выяснять на живой камере, а не гадать.
 */
static const struct {
    unsigned nr;             /* nr, как его ждал бы драйвер (уже +100) */
    const char *what;
} vpss_gone[] = {
    { 115, "OpenChn"       },
    { 121, "GetFramectrl"  },
    { 176, "GetChnGraphV2" },
    { 187, "SetChnApcAttr" },
    { 188, "GetChnApcAttr" },
};
#define NGONE (sizeof vpss_gone / sizeof vpss_gone[0])

/* Насколько сдвинуты номера команд VPSS между библиотекой и драйвером. */
#define VPSS_NR_SHIFT  100

static int verbose = -1;      /* -1 — ещё не читали окружение */
static unsigned char reported[NFIXUPS];
static unsigned char gone_reported[NGONE];
static unsigned char vpss_reported;

/* Сигнатура обязана совпасть с объявлением в musl: там int ioctl(int, int, ...).
 * Тип второго аргумента именно int, а не unsigned long, иначе компилятор справедливо
 * ругается на конфликт объявлений. Номера команд с установленным старшим битом
 * (направление _IOR) при этом приходят отрицательными — поэтому внутри сразу
 * переводим их в беззнаковое, не трогая сами биты. */
static int (*real_ioctl)(int, int, ...);

static void shim_init(void)
{
    if (verbose < 0) {
        const char *v = getenv("ISP_SHIM_VERBOSE");
        verbose = (v && *v == '1') ? 1 : 0;
    }
    if (!real_ioctl) {
        /* Настоящий ioctl из libc. dlsym(RTLD_NEXT) — обычный способ позвать то, что
         * мы собой закрыли; в musl он есть и работает для функций libc. */
        real_ioctl = (int (*)(int, int, ...))dlsym(RTLD_NEXT, "ioctl");
        if (!real_ioctl) {
            fprintf(stderr, "isp_shim: не нашёл настоящий ioctl: %s\n", dlerror());
            abort();          /* без него всё равно ничего не работает */
        }
    }
}

/* Какое устройство за дескриптором. Нужно, чтобы проверить догадку «VPSS-команды и так
 * идут в /dev/isp»: номер команды шим правит, а устройство выбирает вызывающая сторона,
 * и если libdsp шлёт их в /dev/media_process, правка номера бесполезна. */
/* Свой дескриптор /dev/isp для команд VPSS: libdsp его не открывает (см. шапку).
 * Лениво, один раз; при неудаче возвращаем -1 и пропускаем команду как есть. */
static int isp_fd = -1;

static int vpss_dev(void)
{
    if (isp_fd < 0) {
        isp_fd = open("/dev/isp", O_RDWR);
        if (isp_fd < 0)
            fprintf(stderr, "isp_shim: не открыть /dev/isp: %s\n", strerror(errno));
        else
            fprintf(stderr, "isp_shim: /dev/isp открыт сам (fd %d): libdsp этого не делает\n",
                    isp_fd);
    }
    return isp_fd;
}

static const char *fd_dev(int fd)
{
    static char buf[64];
    char link[32];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    const ssize_t n = readlink(link, buf, sizeof buf - 1);
    if (n <= 0)
        return "?";
    buf[n] = 0;
    return buf;
}

/* --------------------------------------------------------------- mmap: диагностика
 * isp_core_init падает на isp_mmap (ошибка 0xa008400b: источник 0xa0 — библиотека, то есть
 * до ядра не дошло). isp_mmap зовёт mmap напрямую, а дескриптор получает снаружи — ровно
 * та же схема, на которой погорел VPSS. Перехватываем, чтобы увидеть, какой это fd.
 * Пока только печатаем: подменять вслепую нельзя, сначала факты. */
static void *(*real_mmap)(void *, size_t, int, int, int, off_t);

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    if (!real_mmap)
        real_mmap = (void *(*)(void *, size_t, int, int, int, off_t))dlsym(RTLD_NEXT, "mmap");

    void *const rc = real_mmap(addr, len, prot, flags, fd, off);

    /* Невыровненное смещение на /dev/mem: ядро обязано ответить EINVAL (mmap требует
     * кратности странице). Библиотека так и делает — в isp_core_init физический адрес
     * регистров берётся из структуры, а там оказывается 0x438 = 1080, то есть высота
     * кадра вместо адреса. Сами адреса зашиты в libispcore константами (0xe8400000 и
     * 0xe8500000) и на железе отображаются без вопросов — проверено пробником memtest.
     * Поэтому здесь подменять нечего вслепую: сначала показываем, что именно пришло. */
    if (fd >= 0 && rc == MAP_FAILED && (off & 0xfff))
        fprintf(stderr, "isp_shim: ВНИМАНИЕ mmap off=0x%lx не кратно 4096 "
                "(0x%lx = %lu — похоже на размер кадра, а не адрес)\n",
                (unsigned long)off, (unsigned long)off, (unsigned long)off);

    /* Отображения своей памяти (fd < 0) не интересны — только устройства. */
    if (fd >= 0)
        fprintf(stderr, "isp_shim: mmap(len=%zu, fd=%d = %s, off=0x%lx) = %s\n",
                len, fd, fd_dev(fd), (unsigned long)off,
                rc == MAP_FAILED ? strerror(errno) : "ok");
    return rc;
}

int ioctl(int fd, int request_signed, ...)
{
    va_list ap;
    va_start(ap, request_signed);
    void *arg = va_arg(ap, void *);
    va_end(ap);

    /* Номер команды — набор битов, а не число: приводим без изменения представления. */
    const unsigned long request = (unsigned long)(unsigned int)request_signed;

    shim_init();

    /*
     * VPSS: тип 'V' -> 'i', nr += 100. Правило общее, поэтому таблицы на 57 строк нет.
     * Размер и направление сохраняем: расходится только адресация.
     */
    if (IOC_TYPE(request) == 'V') {
        const unsigned nr = (unsigned)IOC_NR(request) + VPSS_NR_SHIFT;

        for (unsigned i = 0; i < NGONE; i++) {
            if (vpss_gone[i].nr != nr)
                continue;
            /* Команды у драйвера нет — пропускаем как есть, пусть откажет честно. */
            if (!gone_reported[i]) {
                fprintf(stderr, "isp_shim: FH_VPSS_%s (nr %u -> %u) драйверу неизвестна, "
                        "пропускаю как есть\n",
                        vpss_gone[i].what, (unsigned)IOC_NR(request), nr);
                gone_reported[i] = 1;
            }
            return real_ioctl(fd, request_signed, arg);
        }

        if (nr > 0xff) {           /* за пределы байта nr не выйдет, но проверим */
            fprintf(stderr, "isp_shim: VPSS nr=%u не влезает в байт, пропускаю\n", nr);
            return real_ioctl(fd, request_signed, arg);
        }

        const unsigned long to = IOC_MAKE(IOC_DIR(request), 'i', nr, IOC_SIZE(request));

        if (verbose || !vpss_reported) {
            fprintf(stderr, "isp_shim: VPSS 'V' -> 'i', nr += %d "
                    "(первая: 0x%08lx -> 0x%08lx, fd %d = %s)%s\n",
                    VPSS_NR_SHIFT, request, to, fd, fd_dev(fd),
                    verbose ? "" : " [дальше молча]");
            vpss_reported = 1;
        } else if (verbose) {
            fprintf(stderr, "isp_shim: VPSS 0x%08lx -> 0x%08lx\n", request, to);
        }

        /* Устройство тоже подменяем: libdsp шлёт эти команды в fd 0 (см. шапку). */
        const int dev = vpss_dev();
        return real_ioctl(dev >= 0 ? dev : fd, (int)to, arg);
    }

    /* Чужие команды (не ISP и не VPSS) пропускаем не глядя: шим должен быть незаметен
     * для кодера, vmm, i2c и всего остального. */
    if (IOC_TYPE(request) != 'i')
        return real_ioctl(fd, request_signed, arg);

    for (unsigned i = 0; i < NFIXUPS; i++) {
        if (request != fixups[i].from)
            continue;

        if (verbose || !reported[i]) {
            fprintf(stderr, "isp_shim: %s: 0x%08lx (%u б) -> 0x%08lx (%u б)%s\n",
                    fixups[i].what, fixups[i].from, (unsigned)IOC_SIZE(fixups[i].from),
                    fixups[i].to, (unsigned)IOC_SIZE(fixups[i].to),
                    verbose ? "" : " [дальше молча]");
            reported[i] = 1;
        }

        /* Драйверу нужно больше, чем библиотека выделила под структуру: отдаём свой
         * буфер, а потом переписываем обратно ровно столько, сколько библиотека ждёт.
         * Так драйвер не вылезет за границу чужой памяти. */
        const unsigned from_size = (unsigned)IOC_SIZE(fixups[i].from);
        if (fixups[i].need_bytes > from_size) {
            unsigned char big[256];
            if (fixups[i].need_bytes > sizeof big) {
                fprintf(stderr, "isp_shim: %s требует %u б, буфера мало\n",
                        fixups[i].what, fixups[i].need_bytes);
                return real_ioctl(fd, (int)fixups[i].to, arg);
            }
            memset(big, 0, sizeof big);
            if (arg)
                memcpy(big, arg, from_size);

            int rc = real_ioctl(fd, (int)fixups[i].to, big);

            if (arg)
                memcpy(arg, big, from_size);
            return rc;
        }

        return real_ioctl(fd, (int)fixups[i].to, arg);
    }

    return real_ioctl(fd, request_signed, arg);
}
