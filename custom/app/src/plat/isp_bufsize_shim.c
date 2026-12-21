/* Перехват isp_core_get_buf_size: размер буферов ISP приходит с мусором в старшем
 * полуслове, и из-за этого всё выделение памяти ISP обречено.
 *
 * Почему именно эта функция. API_ISP_MemInit (libisp, 0x5a84) берёт размер так:
 *
 *     5af4:  bl  isp_core_get_buf_size   <- размер в r0
 *     5b1c:  str ip, [lr, #8]            <- кладёт его в описатель, поле +8
 *     5b20:  bl  buffer_malloc_withname
 *
 * Поле +8 — ровно то, что isp_malloc (libispcore, 0x124f0) считает размером пула:
 * free size там вычисляется как [r0+0] + [r0+8] - указатель. При мусоре в старшем
 * полуслове сумма база+размер переполняет 32 бита, делается МЕНЬШЕ базы, и аллокатор
 * отказывает в любом запросе — в логе видели отказ даже на 128 байт.
 *
 * API_ISP_GetBuffSize (0x5b6c) — тонкая обёртка над той же функцией, так что перехват
 * закрывает оба пути сразу.
 *
 * Почему перехват работает: libisp зовёт её через PLT, а символ из основного бинарника
 * имеет приоритет над библиотечным. Настоящую берём через dlsym(RTLD_NEXT).
 *
 * Сколько именно нужно — снято со СТОКА, а не выведено формулой. При работающем ipcam
 * (кадры идут: PIC_START 3758, Sensor FPS 24.92) /proc/driver/vmm показывает:
 *
 *     BLOCK05: phys(0xA2F20000~0xA3211FFF), size: 3016KB, name: "isp"
 *
 * то есть 3 088 384 байта (754 страницы по 4 КиБ) для 1920x1080. Это и берём.
 *
 * Правило «старшее полуслово мусор, младшее верно» проверку эталоном НЕ ПРОШЛО: оно
 * давало 12...60 КиБ, то есть в 50-250 раз меньше нужного. Аллокатор такой размер
 * принимал (отказы isp_malloc пропадали), но буфера на реальные кадры не хватило бы.
 * Оставлять такую «починку» было бы хуже явной ошибки.
 *
 * Почему вообще расходится: сток собран с ISP V1.1.1 17.0.x и слинкован статически
 * (стоковых .so на камере нет вовсе, /usr/app/lib содержит только README), а наши
 * библиотеки — V1.1.0.P12. Это разные ветки SDK, отсюда и несовпадение команд ioctl,
 * из-за которого Buffer_ModuleBufferSizeCacluate не получает размеры модулей.
 *
 * Ограничение, которое надо держать в голове: 3016 КиБ сняты для 1920x1080 при стоковой
 * раскладке каналов. Для другого разрешения значение будет иным, а формулы у нас нет —
 * поэтому для неизвестных размеров кадра масштабируем пропорционально площади и
 * сообщаем об этом в лог.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <dlfcn.h>

/* Пул mmz этой платы: 26 МиБ, 0xA2580000~0xA3F7FFFF (/proc/driver/vmm). */
#define MMZ_POOL_BYTES  (26u * 1024u * 1024u)

/* Эталон, снятый с работающего стокового ipcam: блок "isp" в /proc/driver/vmm. */
#define ETALON_ISP_BYTES  (3016ul * 1024ul)   /* 3 088 384 байта, 754 страницы */
#define ETALON_W          1920u
#define ETALON_H          1080u

static int (*real_get_buf_size)(uint32_t width, uint32_t height);
static int reported;

int isp_core_get_buf_size(uint32_t width, uint32_t height)
{
    if (!real_get_buf_size) {
        real_get_buf_size = (int (*)(uint32_t, uint32_t))
                            dlsym(RTLD_NEXT, "isp_core_get_buf_size");
        if (!real_get_buf_size) {
            fprintf(stderr, "isp_bufsize: не найден настоящий isp_core_get_buf_size\n");
            return -1;
        }
    }

    const int raw = real_get_buf_size(width, height);
    const uint32_t v = (uint32_t)raw;

    /* Размер в пределах пула — библиотека посчитала верно, не вмешиваемся. */
    if (raw > 0 && v <= MMZ_POOL_BYTES)
        return raw;

    /* Иначе подставляем эталон стока, при нужде масштабируя по площади кадра. */
    unsigned long want = ETALON_ISP_BYTES;
    const unsigned long px = (unsigned long)width * height;

    if (px != (unsigned long)ETALON_W * ETALON_H) {
        want = (unsigned long)((double)ETALON_ISP_BYTES * px /
                               ((double)ETALON_W * ETALON_H));
        want = (want + 4095ul) & ~4095ul;           /* округляем до страницы */
        fprintf(stderr, "isp_bufsize: %ux%u не равно эталонным %ux%u — "
                "масштабирую по площади до %lu байт (формулы вендора у нас нет)\n",
                width, height, ETALON_W, ETALON_H, want);
    }

    if (want > MMZ_POOL_BYTES) {
        fprintf(stderr, "isp_bufsize: нужно %lu байт, а в пуле всего %u — "
                "оставляю как есть, пусть ошибка будет явной\n",
                want, MMZ_POOL_BYTES);
        return raw;
    }

    if (!reported) {
        fprintf(stderr, "isp_bufsize: %ux%u -> 0x%08x (мусор) заменяю на %lu байт "
                "(%lu КиБ, эталон стока)\n",
                width, height, v, want, want / 1024ul);
        reported = 1;
    }
    return (int)want;
}

/* ------------------------------------------------- трассировка шагов isp_core_init
 * isp_core_init уходит в общий выход (LINE:710), не печатая, какой именно шаг отказал:
 * две ветви (после isp_core_alloc_buf_addr и после common_init) переходят туда молча.
 * Перехватываем обе функции плюс isp_startup и печатаем настоящие коды возврата.
 * Все три объявлены GLOBAL, так что перехват работает тем же приёмом, что и для ioctl.
 */
#define TRACE_WRAP(name, ...)                                                   \
    static int (*real_##name)(__VA_ARGS__);                                     \
    static void init_##name(void)                                               \
    {                                                                           \
        if (!real_##name)                                                       \
            real_##name = (int (*)(__VA_ARGS__))dlsym(RTLD_NEXT, #name);        \
    }

TRACE_WRAP(common_init, void *)
TRACE_WRAP(isp_startup, void *, void *)

static int trace_on(void) { return getenv("ISP_SHIM_TRACE_INIT") != NULL; }

/* isp_core_alloc_buf_addr перехватывается в isp_alloc_shim.c: там и обход,
 * и трассировка — две её реализации линковщик не примет. */

int common_init(void *ctx)
{
    init_common_init();
    if (!real_common_init)
        return -1;
    const int rc = real_common_init(ctx);
    if (trace_on())
        fprintf(stderr, "isp_trace: common_init(%p) = %d (0x%08x)%s\n",
                ctx, rc, (unsigned)rc, rc ? "  <-- ОТКАЗ" : "");
    return rc;
}

int isp_startup(void *a, void *b)
{
    init_isp_startup();
    if (!real_isp_startup)
        return -1;
    const int rc = real_isp_startup(a, b);
    if (trace_on())
        fprintf(stderr, "isp_trace: isp_startup(%p, %p) = %d (0x%08x)%s\n",
                a, b, rc, (unsigned)rc, rc ? "  <-- ОТКАЗ" : "");
    return rc;
}

/* Buffer_TotalSizeCacluate — именно она решает судьбу alloc_buf_addr:
 *
 *   1805c:  bl  Buffer_TotalSizeCacluate   <- сколько НУЖНО
 *   18060:  ldr r3, [r5, #8]               <- сколько ЕСТЬ (наш эталон)
 *   18068:  cmp r0, r3
 *   18070:  bhi ...                        <- нужно больше -> «not get enough buffer»
 *
 * Она же считает по глобальной таблице размеров модулей, которую наполняет
 * Buffer_ModuleBufferSizeCacluate запросами ioctl — то есть по мусору. Смотрим, что
 * выходит, и при нужде прижимаем к эталону: иначе проверка не пройдёт никогда.
 */
static int (*real_total_size)(void *);
static int total_reported;

int Buffer_TotalSizeCacluate(void *desc)
{
    if (!real_total_size)
        real_total_size = (int (*)(void *))dlsym(RTLD_NEXT, "Buffer_TotalSizeCacluate");
    if (!real_total_size)
        return -1;

    const int rc = real_total_size(desc);
    const uint32_t v = (uint32_t)rc;

    /* ПРИЖИМАТЬ ЭТО ЗНАЧЕНИЕ НЕЛЬЗЯ. Проверено дорого: подмена на эталон (3016 КиБ)
     * провела alloc_buf_addr дальше, после чего камера ушла в зависание — ядро
     * перестало отвечать (пинг с потерями, порты закрыты), понадобилось снятие питания.
     * Причина понятна: число буферов библиотека считает по своей таблице, и если сказать
     * ей «места хватает», она разложит буферы по адресам за пределами выделенного и будет
     * писать в чужую память. Отказ «not get enough buffer» в этом смысле — защита.
     *
     * Поэтому здесь только диагностика: показываем, сколько библиотека хочет на самом
     * деле. Включается ISP_SHIM_TRACE_INIT.
     */
    if (trace_on() && !total_reported) {
        fprintf(stderr, "isp_trace: Buffer_TotalSizeCacluate = %d (0x%08x), "
                "эталон стока %lu байт%s\n",
                rc, (unsigned)v, ETALON_ISP_BYTES,
                (rc > 0 && v <= ETALON_ISP_BYTES) ? "" : "  <-- не влезает");
        total_reported = 1;
    }
    return rc;
}

/* ------------------------------------------- трассировка подшагов isp_startup
 * После обхода alloc_buf_addr падение сместилось внутрь isp_startup: common_init
 * отрабатывает (вернула 0), а сама isp_startup до возврата не доходит. Перехватываем её
 * пять подфункций, чтобы увидеть, на какой именно обрывается. Все они GLOBAL.
 */
#define STARTUP_TRACE(name)                                                      \
    static int (*real_##name)(void *);                                           \
    int name(void *a)                                                            \
    {                                                                            \
        if (!real_##name)                                                        \
            real_##name = (int (*)(void *))dlsym(RTLD_NEXT, #name);              \
        if (!real_##name)                                                        \
            return -1;                                                           \
        if (trace_on())                                                          \
            fprintf(stderr, "isp_trace:   -> " #name "(%p)\n", a);               \
        const int rc = real_##name(a);                                           \
        if (trace_on())                                                          \
            fprintf(stderr, "isp_trace:   <- " #name " = %d\n", rc);             \
        return rc;                                                               \
    }

STARTUP_TRACE(isp_startup_pkg_init)
STARTUP_TRACE(isp_startup_Isp_SetMode)
STARTUP_TRACE(isp_startup_Ispp_Init)
STARTUP_TRACE(isp_startup_Ispf_Init)
STARTUP_TRACE(isp_startup_Chip_Adapt_Init)

/* isp_core_get_buffer_address: заполняет поля isp_core+0x1340..0x1398,
 * которые затем читает isp_startup_pkg_init.
 *
 * Берёт 72-байтовую структуру у драйвера командой 0x40486940, девять раз
 * зовёт _MEM_MAP и отдаёт результат обратно через 0x4048693f. Шим подменяет
 * обе команды на 4-байтовые 0x4004694{0,f}, которые драйвер знает, но те
 * заполняют лишь 4 байта из 72 — остальное остаётся мусором со стека.
 *
 * Трассировка показывает, что именно оседает в полях после вызова.
 */
extern unsigned char isp_core[];

static int (*real_isp_core_get_buffer_address)(void);

int isp_core_get_buffer_address(void)
{
    if (!real_isp_core_get_buffer_address)
        real_isp_core_get_buffer_address =
            (int (*)(void))dlsym(RTLD_NEXT, "isp_core_get_buffer_address");
    if (!real_isp_core_get_buffer_address)
        return -1;

    const int rc = real_isp_core_get_buffer_address();

    if (trace_on()) {
        static const unsigned fields[] = {
            0x1340, 0x1350, 0x1354, 0x1360, 0x1364,
            0x1370, 0x137c, 0x1380, 0x1398,
        };
        fprintf(stderr, "isp_trace: isp_core_get_buffer_address() = %d (0x%08x)\n",
                rc, (unsigned)rc);
        for (unsigned i = 0; i < sizeof fields / sizeof *fields; i++) {
            const uint32_t v = *(const uint32_t *)(isp_core + fields[i]);
            fprintf(stderr, "isp_trace:   [0x%04x] = 0x%08x\n", fields[i], v);
        }
    }
    return rc;
}

/* isp_core_set_mode: кладёт режим пакета в isp_core+0x1398, читая его у
 * драйвера командой 0x40046932 (запись — 0x40046935). Обе команды драйвер
 * знает. Зовётся из API_ISP_MemInit, которая у нас проходит успешно, —
 * значит режим обязан быть установлен, а в поле лежит адрес кучи.
 * Трассировка показывает, зовётся ли она и что возвращает.
 */
static int (*real_isp_core_set_mode)(int);

int isp_core_set_mode(int mode)
{
    if (!real_isp_core_set_mode)
        real_isp_core_set_mode = (int (*)(int))dlsym(RTLD_NEXT, "isp_core_set_mode");
    if (!real_isp_core_set_mode)
        return -1;

    const int rc = real_isp_core_set_mode(mode);

    /* Драйвер на чтение режима (nr=50) отвечает заглушкой: команду принимает,
     * в буфер не пишет, возвращает 0. Поэтому в 0x1398 и 0x13ac оседает
     * неинициализированный стек, а pkg_init выбирает по нему ветку.
     *
     * Стоковая isp_core_set_mode вообще не ходит к драйверу: она пишет
     * константу 3 в три поля (0x1580/0x15a8/0x15d0 своей раскладки).
     *
     * Перенести эту константу к нам НЕЛЬЗЯ — проверено на железе. Наша
     * pkg_init обрабатывает только режимы 0, 1, 2 и 4:
     *     cmp lr,#1     -> ветка 1
     *     bics r6,lr,#2 -> ветка 0/2 (переход при lr ∈ {0,2})
     *     cmp lr,#4     -> ветка 4
     * При lr = 3 ни одна не срабатывает, идёт общий путь с чтением
     * нулевого 0x1350 и падением. Подстановка 3 падение не убрала.
     *
     * Режим 4 выглядел обходным путём: он читает всего пять полей и не
     * трогает 0x1350. Но и он их разыменовывает (str r4,[r2,#4] и далее),
     * а там нули — то же падение, только по другому адресу. Дело не в
     * режиме: пусты сами указатели, см. [[st426-isp-core-mappings]].
     *
     * Ключ оставлен как запись о проверке; толку от него нет.
     */
    if (getenv("ISP_SHIM_MODE3")) {
        uint32_t *const m = (uint32_t *)(isp_core + 0x1398);
        const uint32_t was = *m;
        *m = 3;
        if (trace_on())
            fprintf(stderr, "isp_trace: isp_core_set_mode(%d) = %d, "
                    "[0x1398] 0x%08x -> 3 (как в стоке)\n", mode, rc, was);
        return rc;
    }

    if (trace_on())
        fprintf(stderr, "isp_trace: isp_core_set_mode(%d) = %d, "
                "[0x1398] стало 0x%08x\n",
                mode, rc, *(const uint32_t *)(isp_core + 0x1398));
    return rc;
}
