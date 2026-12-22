/*
 * framegrab.c — снять кадр из буфера канала VPU в файл.
 *
 * Зачем. Счётчики драйвера говорят, что ISP кадр обработал, а чтение
 * отдельных слов через devmem показывает в буфере данные, похожие на
 * картинку. Чтобы убедиться окончательно, кадр надо увидеть целиком:
 * шум от изображения отличается глазом сразу, а по четырём словам —
 * никак.
 *
 * Адрес буфера берём не на глаз: его печатает сам пробник
 * (vpu-ch-0 paddr), а ISP хранит в регистре VPU 0x1350 — там же, куда
 * его кладёт vpu_set_chn_addr (isp.ko 0x145e4).
 *
 * Формат: NV12 (плоскость яркости, затем чередующаяся цветность) —
 * так его складывает железо, судя по паре адресов 0x1350/0x1354 и
 * общему шагу строки 0x1358.
 *
 *   framegrab <физадрес> <ширина> <высота> <файл>
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

int main(int argc, char **argv)
{
	if (argc != 5) {
		fprintf(stderr, "как звать: %s <физадрес> <ширина> <высота> <файл>\n"
				"например:   %s 0xa2888000 1920 1080 /mnt/sdcard/f.nv12\n",
			argv[0], argv[0]);
		return 2;
	}

	unsigned long phys = strtoul(argv[1], NULL, 0);
	unsigned long w = strtoul(argv[2], NULL, 0);
	unsigned long h = strtoul(argv[3], NULL, 0);
	const char *out = argv[4];

	/* Высоту буфера железо выравнивает вверх (у нас канал объявлен как
	 * 1920x1088), и цветность лежит за ней, а не за видимой частью.
	 * Поэтому отображаем с запасом: полторы высоты с выравниванием. */
	unsigned long aligned_h = (h + 15) & ~15UL;
	size_t len = (size_t)w * aligned_h * 3 / 2;

	int fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		perror("/dev/mem");
		return 1;
	}

	/* mmap требует выравнивания на страницу; адрес буфера выровнен на
	 * 64 КиБ (его так выделяет libvmm), так что смещения не нужно. */
	void *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, phys);
	if (p == MAP_FAILED) {
		perror("mmap");
		close(fd);
		return 1;
	}

	FILE *f = fopen(out, "wb");
	if (!f) {
		perror(out);
		munmap(p, len);
		close(fd);
		return 1;
	}

	/* Пишем ровно видимую часть: строки по w байт, h штук — из буфера,
	 * где строка занимает w (шаг 0x1358 равен ширине, без добивки). */
	const uint8_t *y = p;
	for (unsigned long i = 0; i < h; i++)
		fwrite(y + i * w, 1, w, f);
	const uint8_t *c = y + (size_t)w * aligned_h;
	for (unsigned long i = 0; i < h / 2; i++)
		fwrite(c + i * w, 1, w, f);

	fclose(f);

	/* Заодно короткая сводка: по ней видно, кадр это или пустота, даже
	 * не открывая файл. */
	unsigned long sum = 0, mn = 255, mx = 0;
	for (size_t i = 0; i < (size_t)w * h; i += 97) {
		uint8_t v = y[i];
		sum += v;
		if (v < mn) mn = v;
		if (v > mx) mx = v;
	}
	printf("снято %lux%lu в %s\n", w, h, out);
	printf("яркость: от %lu до %lu, среднее %lu\n", mn, mx,
	       sum / (((size_t)w * h + 96) / 97));
	if (mn == mx)
		puts("все отсчёты одинаковы — это не картинка, а заливка");

	munmap(p, len);
	close(fd);
	return 0;
}
