/*
 * ispdetect.c — наблюдать за регистрами детекта входного изображения ISP.
 *
 * Зачем. Отчёт /proc/driver/isp печатает строки "Detect frame size" и
 * "Detect input size", но вычисляет их ПРЯМО В МОМЕНТ ЧТЕНИЯ из живых
 * регистров железа. Разбор v_seq_show (isp.ko 0x2b7c):
 *
 *   [0x1460]            -> полуслово, делитель строк
 *   [0x1464] >> 16      -> полуслово, делитель кадров
 *   [0x1440+0x24]=0x1464 / делитель -> ширина  ("frame size")
 *   [0x1440+0x28]=0x1468 / делитель -> высота
 *
 * То есть это не настройка, а ИЗМЕРЕНИЕ: сколько тактов и строк железо
 * реально насчитало на входе. Ноль в высоте означает, что сигнал кадровой
 * синхронизации до блока не доходит.
 *
 * Однократное чтение через /proc бесполезно: пробник к тому времени уже
 * завершился и поток остановлен. Поэтому читаем регистры сами, в цикле,
 * пока поток идёт.
 *
 * Только чтение, ничего не настраивает: безопасно запускать поверх
 * работающего пробника или стока.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>

#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u

/* Регистры счётчиков входа, названы по разбору v_seq_show. */
#define R_HCNT_DIV 0x1460u	/* делитель по строкам (полуслово)        */
#define R_VCNT_DIV 0x1464u	/* верхнее полуслово — делитель по кадрам  */
#define R_HSIZE    0x1464u	/* то же слово: измеренная ширина          */
#define R_VSIZE    0x1468u	/* измеренная высота                       */

/* Соседние регистры того же блока — чтобы видеть картину целиком. */
static const uint32_t extra[] = {
	0x1440, 0x1444, 0x1448, 0x144c, 0x1450, 0x1454, 0x1458, 0x145c,
	0x1460, 0x1464, 0x1468, 0x146c, 0x1470, 0x1474,
};

int main(int argc, char **argv)
{
	unsigned rounds = 10, delay_ms = 300, i, n;
	volatile uint8_t *regs;
	int fd;

	if (argc > 1)
		rounds = (unsigned)strtoul(argv[1], NULL, 0);
	if (argc > 2)
		delay_ms = (unsigned)strtoul(argv[2], NULL, 0);

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "ispdetect: /dev/mem: %s\n", strerror(errno));
		return 1;
	}
	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ, MAP_SHARED, fd, ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "ispdetect: mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	printf("наблюдаю регистры детекта входа, %u срезов по %u мс\n\n",
	       rounds, delay_ms);

	for (i = 0; i < rounds; i++) {
		uint32_t hdiv, vdiv, hsz, vsz, w, h;

		hdiv = *(volatile uint32_t *)(regs + R_HCNT_DIV) & 0xffffu;
		vdiv = *(volatile uint32_t *)(regs + R_VCNT_DIV) >> 16;
		hsz  = *(volatile uint32_t *)(regs + R_HSIZE);
		vsz  = *(volatile uint32_t *)(regs + R_VSIZE);

		/* Драйвер делит на 1, если делитель нулевой (0x2bec). */
		w = hsz / (hdiv ? hdiv : 1);
		h = vsz / (vdiv ? vdiv : 1);

		printf("срез %2u: детект %ux%u   (hdiv=%u vdiv=%u hsz=0x%08x vsz=0x%08x)\n",
		       i, w, h, hdiv, vdiv, hsz, vsz);

		printf("        ");
		for (n = 0; n < sizeof(extra) / sizeof(extra[0]); n++)
			printf("%04x=%08x%s", extra[n],
			       *(volatile uint32_t *)(regs + extra[n]),
			       (n % 5 == 4) ? "\n        " : " ");
		printf("\n");

		if (i + 1 < rounds)
			usleep(delay_ms * 1000);
	}

	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return 0;
}
