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
