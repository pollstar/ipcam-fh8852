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

/* Главная структура ISP: экспортированная переменная libispcore, 10904 байта. */
extern unsigned char isp_core[];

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

    /* Раскладка описателей по главной структуре. База — экспортированная переменная
     * isp_core (10904 байта); смещения сняты с isp_core_set_addr_to_reg, все внутри неё.
     * Четыре описателя: по разбору функция берёт адреса из 0x13d4 (основной, идёт в
     * большинство регистров), 0x1404, 0x1500 и 0x1514. */
    unsigned char *const base = (unsigned char *)&isp_core;

    static const struct { unsigned off; unsigned share; const char *what; } slots[] = {
        { 0x13d4, 2, "основной (в большинство регистров)" },
        { 0x1404, 4, "второй"                             },
        { 0x1500, 8, "третий"                             },
        { 0x1514, 4, "четвёртый"                          },
    };
    enum { NSLOTS = sizeof slots / sizeof slots[0] };

    /* Делим выделенный блок между описателями. Доли взяты по тому, как часто каждый
     * адрес встречается в set_addr_to_reg; точных размеров вендор не публикует, а
     * расчёт библиотеки нам как раз и недоступен. Границы выравниваем на страницу. */
    unsigned total_share = 0;
    for (unsigned i = 0; i < NSLOTS; i++)
        total_share += slots[i].share;

    uint32_t paddr = out[0], vaddr = out[1];
    uint32_t left = out[2];

    for (unsigned i = 0; i < NSLOTS; i++) {
        uint32_t part = (uint32_t)(((uint64_t)out[2] * slots[i].share) / total_share);
        part &= ~0xfffu;                       /* на страницу */
        if (i == NSLOTS - 1 || part > left)
            part = left & ~0xfffu;
        if (part == 0) {
            fprintf(stderr, "isp_alloc: доля %u вышла нулевой — раскладка не получилась\n", i);
            return -1;
        }

        struct sdk_buf *const slot = (struct sdk_buf *)(base + slots[i].off);
        slot->paddr = paddr;
        slot->vaddr = vaddr;
        slot->size  = part;

        fprintf(stderr, "isp_alloc:   [0x%04x] paddr=0x%08x size=%-8u %s\n",
                slots[i].off, paddr, part, slots[i].what);

        paddr += part;
        vaddr += part;
        left  -= part;
    }

    /* Теперь адреса можно разложить по регистрам — это делает сама библиотека. */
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
