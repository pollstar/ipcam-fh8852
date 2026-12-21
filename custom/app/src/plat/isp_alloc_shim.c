/* Обход isp_core_alloc_buf_addr: выделяем память ISP сами, по эталонной раскладке стока.
 *
 * Зачем. Настоящая alloc_buf_addr отказывает («isp core init not get enough buffer»),
 * потому что Buffer_TotalSizeCacluate из нашей ветки (V1.1.0.P12) считает по формулам,
 * не сходящимся с этим железом (V1.1.1 17.0.x), и требует сотни мегабайт при пуле 26 МиБ.
 * Прижимать её результат нельзя — камера зависает намертво (проверено, см.
 * doc/fullhan-api.md). Поэтому расчёт не чиним, а обходим: раскладка рабочей системы
 * известна точно, снята дважды с живого стока (/proc/driver/vmm и remap_pfn_range).
 *
 * Что делает настоящая функция (0x18028), по разбору:
 *   1. isp_core_init_alloc, затем три расчёта размеров;
 *   2. сверка «нужно <= есть» — здесь и отказывает;
 *   3. Buffer_Malloc — раскладывает буферы, записывая их описатели в главную структуру
 *      ISP начиная со смещения 0x13d4 (далее 0x1404, 0x1500, 0x1514);
 *   4. четыре ioctl: nr=4 (запись 120 б), nr=32, nr=5 (чтение 120 б), nr=51 — все
 *      совпадают с таблицей драйвера;
 *   5. isp_core_set_addr_to_reg — переводит адреса через __get_phy_addr и раскладывает
 *      по 17 регистрам ISP (0xdc, 0xe4, 0x430, 0x438, 0x440, 0x504, 0x554, 0x71c, 0x804,
 *      0x854, 0xa00, 0xb10, 0xd04, 0xe40, 0xe44, 0xe48, 0xe4c) в обоих отображениях.
 *
 * __get_phy_addr(p) = *(uint32*)p, то есть описатель буфера начинается с физического
 * адреса — ровно как возвращает buffer_malloc_withname: {paddr, vaddr, size}.
 *
 * ВАЖНО, чего эта подмена НЕ делает: она не исправляет расчёт числа буферов. Если
 * библиотеке дальше понадобится больше буферов, чем мы разложили, она залезет за границу.
 * Поэтому выделяем ровно эталонные 3016 КиБ одним блоком с именем "isp" — как сток, — и
 * при первом же признаке, что этого мало, лучше получить честный отказ.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <dlfcn.h>

/* Эталон стока: блок "isp" в /proc/driver/vmm при работающем ipcam. */
#define ISP_BLOCK_BYTES  (3016u * 1024u)    /* 3 088 384 */
#define ISP_BLOCK_ALIGN  0x10000u           /* как просит сам SDK: 64 КиБ */

/* Описатель буфера SDK: {физический адрес, виртуальный, размер} — первым полем paddr,
 * что и читает __get_phy_addr. */
struct sdk_buf { uint32_t paddr, vaddr, size; };

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
                                  const char *name);
extern int isp_core_set_addr_to_reg(void);
extern int isp_core_get_buffer_address(void);

/* Главная структура ISP: экспортированная переменная libispcore, 10904 байта. */
extern unsigned char isp_core[];

/* Число буферов по модулям и таблица их размеров — обе из libispcore. */
extern void Buffer_GetBufferNum(void *desc);
extern uint32_t core_size[];

static int (*real_alloc_buf_addr)(void *, unsigned, unsigned);

int isp_core_alloc_buf_addr(void *ctx, unsigned width, unsigned height)
{
    if (!real_alloc_buf_addr)
        real_alloc_buf_addr = (int (*)(void *, unsigned, unsigned))
                              dlsym(RTLD_NEXT, "isp_core_alloc_buf_addr");

    /* По умолчанию ничего не подменяем: обход включается явно. */
    if (!getenv("ISP_SHIM_ALLOC")) {
        if (!real_alloc_buf_addr)
            return -1;
        const int rc0 = real_alloc_buf_addr(ctx, width, height);
        if (getenv("ISP_SHIM_TRACE_INIT"))
            fprintf(stderr, "isp_trace: isp_core_alloc_buf_addr(%p, %u, %u) = %d (0x%08x)%s\n",
                    ctx, width, height, rc0, (unsigned)rc0, rc0 ? "  <-- ОТКАЗ" : "");
        return rc0;
    }

    uint32_t out[3] = { 0, 0, 0 };
    const int rc = buffer_malloc_withname(out, ISP_BLOCK_BYTES, ISP_BLOCK_ALIGN, "isp");
    if (rc != 0 || out[0] == 0) {
        fprintf(stderr, "isp_alloc: buffer_malloc_withname(%u) = %d, paddr=0x%08x — "
                "выделить эталонный блок не вышло\n", ISP_BLOCK_BYTES, rc, out[0]);
        return rc ? rc : -1;
    }

    fprintf(stderr, "isp_alloc: блок isp выделен: paddr=0x%08x vaddr=0x%08x size=%u "
            "(%u КиБ, эталон стока)\n", out[0], out[1], out[2], out[2] / 1024u);
    fprintf(stderr, "isp_alloc: сток держит этот блок по 0xa2f20000 — совпадение адреса "
            "%s\n", out[0] == 0xa2f20000u ? "ТОЧНОЕ" : "иное (пул разложен не так)");

    /* Раскладка описателей. Доли больше не выдумываем: число буферов и размеры модулей
     * спрашиваем у самой библиотеки — Buffer_GetBufferNum (16 слов) и экспортированная
     * таблица core_size (18 слов). Снято на железе пробником bufmap:
     *
     *   [ 0] 2073600 x1   <- кадр Y, ровно 1920*1080
     *   [ 1]  129664 x1      статистика
     *   [ 2]  129664 x1      статистика
     *   [ 3]  691200 x0   <- буферов 0, но эталону стока соответствует 1 (см. ниже)
     *   [ 4]     128 x1,  [ 5] 2048 x1,  [ 6] 256 x3,  [ 9] 7680 x1,  [13] 20480 x1
     *
     * Сумма произведений = 2 364 032. Эталон стока 3 088 384. Разница 724 352 почти
     * равна модулю [3] (691 200), а остаток 33 152 — это поправки формулы из полей
     * isp_core 0x678/0x6a0/0x6c8 с выравниванием на 128. То есть эталон сходится, если
     * у модуля [3] один буфер, а не ноль: в нашей ветке библиотеки он отключён.
     *
     * Описатели раскладываем подряд, каждый на границе страницы. Первые четыре поля
     * (0x13d4, 0x1404, 0x1500, 0x1514) — те, что читает isp_core_set_addr_to_reg.
     */
    unsigned char *const base = (unsigned char *)&isp_core;

    uint32_t nums[16];
    memset(nums, 0, sizeof nums);
    Buffer_GetBufferNum(nums);

    /* Размер под каждый из четырёх описателей: сколько просит соответствующий модуль.
     * Соответствие полей и модулей взято по порядку, в котором set_addr_to_reg их
     * использует; точного отображения вендор не публикует. */
    static const unsigned slot_off[4] = { 0x13d4, 0x1404, 0x1500, 0x1514 };
    static const unsigned slot_mod[4] = { 0, 1, 3, 2 };   /* кадр, стат., большой, стат. */

    uint32_t paddr = out[0], vaddr = out[1], left = out[2];

    for (unsigned i = 0; i < 4; i++) {
        const unsigned m = slot_mod[i];
        uint32_t want = core_size[m] * (nums[m] ? nums[m] : 1u);
        want = (want + 0xfffu) & ~0xfffu;              /* на страницу */

        if (want > left) {
            fprintf(stderr, "isp_alloc: модулю %u нужно %u, осталось %u — не вмещается\n",
                    m, want, left);
            return -1;
        }

        struct sdk_buf *const slot = (struct sdk_buf *)(base + slot_off[i]);
        slot->paddr = paddr;
        slot->vaddr = vaddr;
        slot->size  = want;

        fprintf(stderr, "isp_alloc:   [0x%04x] модуль %u: paddr=0x%08x size=%-8u "
                "(core_size %u x %u)\n",
                slot_off[i], m, paddr, want, core_size[m], nums[m] ? nums[m] : 1u);

        paddr += want;
        vaddr += want;
        left  -= want;
    }

    fprintf(stderr, "isp_alloc: осталось неразобранным %u байт из %u\n", left, out[2]);

    /* Теперь адреса можно разложить по регистрам — это делает сама библиотека. */
    /* Поля isp_core+0x1338..0x1384 заполняет только isp_core_get_buffer_address,
     * и именно их читает isp_startup_pkg_init. В нашем обходе этого звена нет,
     * поэтому поля остаются нулями, pkg_init разыменовывает ноль и падает:
     *
     *   ldr r5,[ip,#848]   -> isp_core+0x1350 = 0
     *   add r5,r5,#456     -> 0x1c8
     *   str r5,[r1,#60]    -> запись по 0x1c8 -> SIGSEGV
     *
     * Звать настоящую get_buffer_address нельзя: она шлёт 0x40486940, шим
     * подменяет её на драйверную 0x40046940, а та — блокирующее ожидание
     * прерывания (init_wait_entry/prepare_to_wait_event/schedule_timeout).
     * Пока ISP не запущен, прерывания нет и вызов виснет навсегда —
     * проверено, пробник снимался по таймауту, два блока по 3016 КиБ
     * остались за мёртвым процессом.
     *
     * ОПАСНО: заполнять эти поля своими отображениями НЕЛЬЗЯ. Проверено
     * на железе — ядро виснет намертво, камера не отвечает ни по сети,
     * ни по UART (консоль молчит и на ввод), сторожевой таймер не
     * срабатывает, требуется снятие питания. Регистровые поля 0x1338 и
     * 0x133c библиотека отображает сама; подставив в соседние поля
     * адреса обычной памяти, мы подсовываем ISP не те области.
     * Настоящие физадреса приходят из 72-байтовой структуры, которую
     * отдаёт команда, отсутствующая в нашем драйвере.
     *
     * Оставлено под ключом ISP_SHIM_MAPFILL только как запись о проверке.
     * Включать нельзя.
     *
     * Ниже — девять вызовов _MEM_MAP, повторённые из неё.
     * Длины взяты из её кода и сходятся с таблицей core_size:
     * 2048 = core_size[5], 256 = core_size[6] при nums[6] = 3 — ровно три
     * вызова по 256 байт. Первые две области — регистры, их физические
     * адреса зашиты в самой библиотеке. Остальные пять живут в нашем блоке.
     */
    /* Режим пакета: isp_startup_pkg_init читает isp_core+0x1398 ПЕРВЫМ и по
     * нему выбирает ветку (cmp #1 / bics #2 / cmp #4). Значение туда кладёт
     * isp_core_set_mode, читая его у драйвера командой 0x40046932 (запись —
     * 0x40046935; обе драйвер знает). Её зовёт API_ISP_MemInit, которая у нас
     * проходит успешно, так что режим обязан быть установлен. Смотрим, что там.
     */
    {
        fprintf(stderr, "isp_alloc: адрес isp_core = %p\n", (void *)base);
        const uint32_t mode = *(const uint32_t *)(base + 0x1398);
        const uint32_t m3ac = *(const uint32_t *)(base + 0x13ac);
        fprintf(stderr, "isp_alloc: режим пакета [0x1398] = 0x%08x%s, [0x13ac] = 0x%08x\n",
                mode,
                (mode == 0 || mode == 1 || mode == 2 || mode == 4)
                    ? " (допустимый)" : " <-- НЕ режим, мусор",
                m3ac);
    }

    if (getenv("ISP_SHIM_MAPFILL")) {
        static const struct {
            unsigned field;      /* куда класть виртуальный адрес */
            unsigned len;        /* длина области */
            unsigned long phys;  /* 0 — брать из нашего блока */
            const char *what;
        } maps[] = {
            { 0x1338,  8960, 0xe8400000ul, "ispp_reg" },
            { 0x133c, 40960, 0xe8500000ul, "isp_reg"  },
            { 0x1344,    16, 0,            "tbl-16"   },
            { 0x1354,  2048, 0,            "tbl-2048" },
            { 0x1364,   256, 0,            "tbl-256a" },
            { 0x1374,   256, 0,            "tbl-256b" },
            { 0x1384,   256, 0,            "tbl-256c" },
        };

        for (unsigned i = 0; i < sizeof maps / sizeof *maps; i++) {
            uint32_t *const slot = (uint32_t *)(base + maps[i].field);

            if (maps[i].phys) {
                /* Регистры уже отображены самой библиотекой на раннем шаге:
                 * если поле заполнено, не трогаем. */
                if (*slot) {
                    fprintf(stderr, "isp_alloc:   [0x%04x] %-9s уже отображено: 0x%08x\n",
                            maps[i].field, maps[i].what, *slot);
                    continue;
                }
                fprintf(stderr, "isp_alloc:   [0x%04x] %-9s пусто, ожидали отображение\n",
                        maps[i].field, maps[i].what);
                continue;
            }

            const uint32_t take = (maps[i].len + 0xfffu) & ~0xfffu;
            if (take > left) {
                fprintf(stderr, "isp_alloc:   [0x%04x] %-9s: нужно %u, осталось %u\n",
                        maps[i].field, maps[i].what, take, left);
                return -1;
            }

            *slot = vaddr;
            fprintf(stderr, "isp_alloc:   [0x%04x] %-9s: vaddr=0x%08x paddr=0x%08x len=%u\n",
                    maps[i].field, maps[i].what, vaddr, paddr, maps[i].len);

            paddr += take;
            vaddr += take;
            left  -= take;
        }

        fprintf(stderr, "isp_alloc: после раскладки таблиц осталось %u байт\n", left);
    }

    const int rc2 = isp_core_set_addr_to_reg();
    fprintf(stderr, "isp_alloc: isp_core_set_addr_to_reg() = %d%s\n",
            rc2, rc2 ? "  <-- ОТКАЗ" : "");
    if (rc2 != 0)
        return rc2;

    fprintf(stderr, "isp_alloc: обход выполнен, отдаю успех вместо «not get enough buffer»\n");

    /* ЧЕМ ЭТО КОНЧАЕТСЯ СЕЙЧАС: isp_core_init идёт дальше и падает с segfault уже в
     * следующих шагах (common_init / isp_startup / stat_init / Fifo_Init). Камера при
     * этом цела — падение пользовательское, ядро молчит, mmz освобождается полностью.
     *
     * Причина понятна: настоящая alloc_buf_addr, кроме выделения и set_addr_to_reg,
     * заполняет в isp_core ещё и поля, которых мы не знаем (Buffer_Malloc раскладывает
     * не четыре описателя, а целый массив — число буферов считает Buffer_GetBufferNum,
     * и именно его результат нам недоступен). Дальнейшие шаги читают эти поля.
     *
     * То есть обход доводит дело до выделения памяти, но не заменяет раскладку буферов
     * целиком. Чтобы идти дальше, нужна раскладка Buffer_Malloc — её и разбирать
     * следующей, либо возвращаться к варианту со своими ioctl в обход всей libispcore.
     */
    return 0;
}
