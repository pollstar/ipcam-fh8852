/* memdump — выгрузить область физической памяти в файл.
 *
 * Нужен, чтобы снять кадр из буфера ЛЮБОГО приложения, в том числе
 * стокового, не вмешиваясь в его работу: адрес буфера виден в
 * /proc/driver/vpu, а дальше нужна только карта памяти.
 *
 * Через dd из /dev/mem это не получается: ядро отдаёт такие области
 * только по mmap, и dd читает ноль байт без признака ошибки.
 *
 * Только чтение. Поверх стока безопасен.
 *
 *   memdump <физадрес> <длина> <файл>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

int main(int argc, char **argv)
{
	unsigned long addr, len;
	int fd;
	void *p;
	FILE *f;

	if (argc != 4) {
		fprintf(stderr, "вызов: memdump <физадрес> <длина> <файл>\n");
		return 1;
	}
	addr = strtoul(argv[1], NULL, 0);
	len = strtoul(argv[2], NULL, 0);

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "/dev/mem: %s\n", strerror(errno));
		return 1;
	}
	p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, addr);
	if (p == MAP_FAILED) {
		fprintf(stderr, "mmap 0x%lx+0x%lx: %s\n", addr, len,
			strerror(errno));
		close(fd);
		return 1;
	}
	f = fopen(argv[3], "wb");
	if (!f) {
		fprintf(stderr, "%s: %s\n", argv[3], strerror(errno));
		munmap(p, len);
		close(fd);
		return 1;
	}
	fwrite(p, 1, len, f);
	fclose(f);
	printf("снято 0x%lx..0x%lx -> %s\n", addr, addr + len, argv[3]);
	munmap(p, len);
	close(fd);
	return 0;
}
