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
 * Чиним по тому же правилу, что и везде: старшее полуслово — мусор, младшее верно.
 * Проверено на пяти независимых наблюдениях (0x8000, 0x9000, 0x9100, 0xc500, 0xf100 —
 * 32...60 КиБ, все кратны 256). Если однажды придёт размер в пределах пула, не трогаем:
 * правка отключится сама.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <dlfcn.h>

/* Пул mmz этой платы: 26 МиБ, 0xA2580000~0xA3F7FFFF (/proc/driver/vmm). */
#define MMZ_POOL_BYTES  (26u * 1024u * 1024u)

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

    const uint32_t low = v & 0xffffu;
    if (low == 0 || low > MMZ_POOL_BYTES) {
        fprintf(stderr, "isp_bufsize: %ux%u -> 0x%08x, младшее полуслово 0x%04x "
                "на размер не похоже — оставляю как есть\n",
                width, height, v, low);
        return raw;
    }

    if (!reported) {
        fprintf(stderr, "isp_bufsize: %ux%u -> 0x%08x (%d) правлю на %u байт (%.1f КиБ): "
                "старшее полуслово — мусор\n",
                width, height, v, raw, low, low / 1024.0);
        reported = 1;
    }
    return (int)low;
}
