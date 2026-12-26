/*
 * Чтение статистики яркости ISP. Общее для автоэкспозиции и баланса белого.
 */

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#include "isp_core.h"
#include "isp_stat.h"

/* Буфер статистики: регистр 0x0524 держит физический адрес записи, которую
 * железо заполняет сейчас. Записей три, по кольцу, шаг 0x60c8, поэтому
 * указатель надо перечитывать перед каждым замером.
 *
 * Сетка яркости лежит по смещению +0x2030 от него: 1024 блока, на каждый по
 * ЧЕТЫРЕ 32-битных слова:
 *     слово0  сумма яркости по блоку
 *     слово1  число пикселей в блоке (480)
 *     слово2  минимум по блоку
 *     слово3  максимум по блоку
 *
 * Это четыре таблицы 16x16 подряд, каждая на весь кадр, — каналы байера;
 * по порядку красный, два зелёных, синий (проверено по предметам), а в
 * повёрнутом на 180° кадре — синий, два зелёных, красный.
 *
 * Прежде здесь читалась страница указателя и бралось первое, что похоже на
 * начало записи. По +0x0000 сетки нет, поэтому находился хвост СОСЕДНЕЙ
 * записи: несколько десятков последних блоков кадра и мусор за ними. Замер
 * из-за этого расходился в разы между запусками в одной и той же сцене. */
#define REG_STAT_PTR	0x0524u
#define STAT_GRID_OFF	0x2030u
#define STAT_BYTES	(STAT_PLANES * STAT_CELLS * 16u)

/* Больше разрядности сенсора — значит, в слове не сумма, а мусор. */
#define STAT_SUM_MAX	(4095u * STAT_CELL_PX)

/* Предупредить один раз: читаем несколько раз в секунду. */
static int fail(const char *what, uint32_t addr)
{
	static int said;

	if (!said++)
		fprintf(stderr, "stat: %s (0x%08x)\n", what, addr);
	return -1;
}

int isp_stat_read(struct isp_stat *st)
{
	static int memfd = -1;
	const volatile uint32_t *w;
	uint32_t ptr, addr, page;
	unsigned p, i;
	size_t len;
	void *m;
	int bad = 0;

	if (memfd < 0) {
		memfd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
		if (memfd < 0)
			return fail("/dev/mem не открыт", 0);
	}

	ptr = isp_core_read(REG_STAT_PTR);
	if (ptr == 0)
		return fail("указатель нулевой", 0);

	addr = ptr + STAT_GRID_OFF;
	page = addr & ~0xfffu;
	len = (addr - page) + STAT_BYTES;
	m = mmap(NULL, len, PROT_READ, MAP_SHARED, memfd, page);
	if (m == MAP_FAILED)
		return fail("mmap не прошёл", page);
	w = (const volatile uint32_t *)((const char *)m + (addr - page));

	for (p = 0; p < STAT_PLANES && !bad; p++) {
		uint32_t *dst = st->sum[isp_core_blue_first() ? STAT_PLANES - 1 - p : p];

		for (i = 0; i < STAT_CELLS; i++, w += 4) {
			uint32_t sum = w[0];

			if (w[1] != STAT_CELL_PX || sum > STAT_SUM_MAX) {
				bad = 1;
				break;
			}
			dst[i] = sum;
		}
	}
	munmap(m, len);

	/* Неполная сетка описывает не весь кадр — такой замер пропускаем. */
	return bad ? fail("сетка не готова", addr) : 0;
}
