/* detectwatch — слежение за регистрами обнаружения кадра ISP.
 *
 * Зачем. Сравнение работающего стока с нашим пробником дало единственное
 * расхождение по существу:
 *
 *     поле                сток          мы
 *     ISP Resolution      1920x1080     1920x1080   <- совпадает
 *     Detect frame size   6348x1350     6349x0
 *     Detect input size   1920x1080     0x0
 *     Vi Overflow                 0     797
 *
 * ОТКУДА БЕРУТСЯ ЭТИ ЧИСЛА
 *
 * Разбор v_seq_show показал главное: высота НЕ ЧИТАЕТСЯ ГОТОВОЙ
 * ниоткуда, драйвер ВЫЧИСЛЯЕТ её делением. Поля 0x2bc..0x2c6 в
 * структуре fh81_isp — это кэш результата, а не источник:
 *
 *     [0x2bc] ширина кадра = isp_read(0x1460)
 *     [0x2be] высота кадра = isp_read(0x1464) / [0x2bc]
 *     [0x2c4] ширина входа = isp_read(0x1460)
 *     [0x2c6] высота входа = isp_read(0x1468) / [0x2c4]
 *     [0x2c8] ISP Resolution W = (isp_read(0x138) & 0xfff) + 1
 *
 * Деление защищено: нулевой делитель заменяется единицей. Значит нуль
 * в высоте означает одно из двух — либо нулевой ЧИСЛИТЕЛЬ (0x1464 или
 * 0x1468), либо частное меньше единицы. Этот пробник читает и сами
 * регистры, и повторяет деление, чтобы отличить одно от другого.
 *
 * Регистры 0x1460/0x1464/0x1468 — счётчики ЖЕЛЕЗА: сколько тактов в
 * строке и сколько всего пикселей пришло. Их никто не задаёт.
 *
 * ПРЕЖНЯЯ ОШИБКА, чтобы не повторить. Сначала этот пробник читал
 * 0x2bc..0x2ca прямо по 0xe8400000, приняв смещения структуры за
 * смещения регистров. Получился мусор: 9858x0 и 39771x39774. База
 * fh81_isp — структура драйвера в памяти ядра, и настоящие регистры
 * драйвер берёт из её поля [0x28] через isp_read.
 *
 * Одно чтение ничего не доказывает: поле sf heigh в /proc/driver/mipi
 * мерцает между 1080 и нулём И У СТОКА ТОЖЕ, и на этом я уже один раз
 * сделал неверный вывод. Поэтому читаем много раз подряд.
 *
 * Только чтение, поверх стока безопасен.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u

/* Настоящие регистры железа, как их читает v_seq_show. */
#define R_LINE_TICKS 0x1460   /* тактов в строке: делитель обеих высот */
#define R_FRAME_PIX  0x1464   /* всего пикселей кадра С БЛАНКАМИ */
#define R_INPUT_PIX  0x1468   /* всего пикселей полезной части */
#define R_RES        0x138    /* заданное разрешение: младшие 12 бит + 1 */

int main(int argc, char **argv)
{
	unsigned n = 20, delay_ms = 50;
	int fd;
	volatile unsigned char *regs;
	unsigned fh_nz = 0, ih_nz = 0, pix_nz = 0;

	if (argc > 1)
		n = (unsigned)strtoul(argv[1], NULL, 0);
	if (argc > 2)
		delay_ms = (unsigned)strtoul(argv[2], NULL, 0);

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		perror("open /dev/mem");
		return 1;
	}
	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ, MAP_SHARED, fd,
		    ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		perror("mmap");
		close(fd);
		return 1;
	}

#define RD32(off) (*(volatile unsigned int *)(regs + (off)))

	printf("  #   0x1460 (такты|активных)   0x1464 кадр   0x1468 вход"
	       "   -> строк кадра   строк входа\n");

	for (unsigned i = 0; i < n; i++) {
		unsigned ticks = RD32(R_LINE_TICKS);
		unsigned fpix  = RD32(R_FRAME_PIX);
		unsigned ipix  = RD32(R_INPUT_PIX);

		/* 0x1460 — ДВА поля в одном слове; разрядность снята с
		 * работающего стока, где оно равно 125835468:
		 *   младшие 16 бит — тактов в строке        (6348)
		 *   старшие 16 бит — активных пикселей      (1920)
		 * Драйвер делит на младшую половину, её и берём делителем. */
		unsigned tk = ticks & 0xffff;
		unsigned act = ticks >> 16;
		unsigned div = tk ? tk : 1;
		unsigned fh = fpix / div;
		unsigned ih = ipix / div;

		if (fh)
			fh_nz++;
		if (ih)
			ih_nz++;
		if (ipix)
			pix_nz++;

		printf("%4u   %10u (%5u|%5u)   %10u   %10u   -> %6u   %6u\n",
		       i, ticks, tk, act, fpix, ipix, fh, ih);

		if (delay_ms)
			usleep(delay_ms * 1000);
	}

	printf("\nвысота кадра ненулевая: %u из %u\n", fh_nz, n);
	printf("высота входа ненулевая: %u из %u\n", ih_nz, n);
	printf("счётчик пикселей входа (0x1468) ненулевой: %u из %u\n",
	       pix_nz, n);
	printf("заданное разрешение (0x138): %u\n", (RD32(R_RES) & 0xfff) + 1);

	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return 0;
}
