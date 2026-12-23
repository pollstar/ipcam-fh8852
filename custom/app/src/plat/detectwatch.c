/* detectwatch — слежение за регистрами обнаружения кадра ISP.
 *
 * Зачем. Сравнение работающего стока с нашим пробником дало единственное
 * расхождение по существу, и оно в этих регистрах:
 *
 *     поле                сток          мы
 *     Detect frame size   6348x1350     6349x0
 *     Detect input size   1920x1080     0x0
 *     Vi Overflow         0             797
 *
 * Ширину железо считает и у нас (6349 против 6348 — это такты строки,
 * расхождение в один такт несущественно), а высота нулевая, и полезная
 * часть кадра нулевая целиком. Именно поэтому вход переполняется: ISP
 * не видит, где кадр кончается по вертикали.
 *
 * Эти регистры заполняет САМО ЖЕЛЕЗО: во всём isp.ko к ним обращается
 * только v_seq_show, и только на чтение. Значит нули — не упущение в
 * нашей настройке, а признак того, что приёмник не досчитывает строки.
 *
 * Одно чтение тут ничего не доказывает: поле sf heigh в /proc/driver/mipi
 * мерцает между 1080 и нулём И У СТОКА ТОЖЕ, и на этом я уже один раз
 * сделал неверный вывод. Поэтому читаем МНОГО раз подряд и смотрим на
 * картину в целом: мёртвый ноль и мерцающий ноль — разные вещи.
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

/* Смещения из разбора v_seq_show. Все величины 16-битные. */
#define R_FRAME_W 0x2bc
#define R_FRAME_H 0x2be
#define R_INPUT_W 0x2c4
#define R_INPUT_H 0x2c6
#define R_RES_W   0x2c8
#define R_RES_H   0x2ca

int main(int argc, char **argv)
{
	unsigned n = 20, delay_ms = 50;
	int fd;
	volatile unsigned char *regs;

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

#define RD16(off) (*(volatile unsigned short *)(regs + (off)))

	printf("  #   frame WxH      input WxH      resolution WxH\n");

	/* Считаем, сколько раз высота оказалась ненулевой: это и есть
	 * ответ на вопрос «мёртвый ноль или мерцающий». */
	unsigned fh_nz = 0, ih_nz = 0;

	for (unsigned i = 0; i < n; i++) {
		unsigned fw = RD16(R_FRAME_W), fh = RD16(R_FRAME_H);
		unsigned iw = RD16(R_INPUT_W), ih = RD16(R_INPUT_H);
		unsigned rw = RD16(R_RES_W),   rh = RD16(R_RES_H);

		if (fh)
			fh_nz++;
		if (ih)
			ih_nz++;

		printf("%4u   %5ux%-5u    %5ux%-5u    %5ux%-5u\n",
		       i, fw, fh, iw, ih, rw, rh);

		if (delay_ms)
			usleep(delay_ms * 1000);
	}

	printf("\nвысота кадра ненулевая: %u из %u\n", fh_nz, n);
	printf("высота входа ненулевая: %u из %u\n", ih_nz, n);

	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return 0;
}
