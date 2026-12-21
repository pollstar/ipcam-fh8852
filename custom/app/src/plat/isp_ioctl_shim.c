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
 * Если драйвер вдруг окажется другой сборки, таблица станет неверной — поэтому шим
 * не молчит: о каждой подмене он сообщает один раз (ISP_SHIM_VERBOSE=1 — о каждой).
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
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

static int verbose = -1;      /* -1 — ещё не читали окружение */
static unsigned char reported[NFIXUPS];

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

int ioctl(int fd, int request_signed, ...)
{
    va_list ap;
    va_start(ap, request_signed);
    void *arg = va_arg(ap, void *);
    va_end(ap);

    /* Номер команды — набор битов, а не число: приводим без изменения представления. */
    const unsigned long request = (unsigned long)(unsigned int)request_signed;

    shim_init();

    /* Чужие команды (не ISP) пропускаем не глядя: шим должен быть незаметен для
     * кодера, vmm, i2c и всего остального. */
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
