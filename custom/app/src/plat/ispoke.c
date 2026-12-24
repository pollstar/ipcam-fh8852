/*
 * ispoke.c — прочитать или записать отдельный регистр ISP на живом потоке.
 *
 * Зачем. Проверять настройку перезапуском пробника нельзя: он заново
 * инициализирует весь ISP, и тогда непонятно, что подействовало — новое
 * значение регистра или сама переинициализация. Приём, который сработал с
 * регистрами сенсора (snsregs w ...), нужен и для ISP: меняем ОДИН регистр
 * у работающего тракта и сразу смотрим на следующий кадр.
 *
 * ispdump намеренно оставлен только читающим, чтобы его можно было без
 * опаски запускать поверх стока. Запись живёт здесь, отдельно.
 *
 * ВНИМАНИЕ: писать можно только в известные регистры ISP. Произвольные
 * физические адреса не перебирать — обращение по несуществующему адресу
 * вешает шину, и помогает только снятие питания.
 *
 *   ispoke <смещение>                 — прочитать
 *   ispoke <смещение> <значение>      — записать и прочитать назад
 *   ispoke <смещение> <значение> ...  — несколько пар за один запуск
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

int main(int argc, char **argv)
{
	volatile uint8_t *regs;
	int fd, i, rc = 0;

	if (argc < 2) {
		fprintf(stderr,
			"ispoke <смещение> [значение] [<смещение> <значение> ...]\n"
			"  смещение — от начала регистров ISP, кратно 4, меньше 0x%x\n",
			ISP_REG_SIZE);
		return 2;
	}

	fd = open("/dev/mem", O_RDWR | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "ispoke: /dev/mem: %s\n", strerror(errno));
		return 1;
	}

	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ | PROT_WRITE,
		    MAP_SHARED, fd, ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "ispoke: mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	/* Один аргумент — просто чтение. */
	if (argc == 2) {
		uint32_t off = (uint32_t)strtoul(argv[1], NULL, 0);
		if ((off & 3u) || off + 4u > ISP_REG_SIZE) {
			fprintf(stderr, "ispoke: смещение 0x%x вне области\n", off);
			rc = 2;
		} else {
			printf("  [0x%04x] = 0x%08x\n", off,
			       *(volatile uint32_t *)(regs + off));
		}
		goto out;
	}

	for (i = 1; i + 1 < argc; i += 2) {
		uint32_t off = (uint32_t)strtoul(argv[i], NULL, 0);
		uint32_t val = (uint32_t)strtoul(argv[i + 1], NULL, 0);
		uint32_t was, back;

		if ((off & 3u) || off + 4u > ISP_REG_SIZE) {
			fprintf(stderr, "ispoke: смещение 0x%x вне области\n", off);
			rc = 2;
			continue;
		}

		was = *(volatile uint32_t *)(regs + off);
		*(volatile uint32_t *)(regs + off) = val;
		back = *(volatile uint32_t *)(regs + off);

		printf("  [0x%04x] было 0x%08x <= 0x%08x  (читается 0x%08x)%s\n",
		       off, was, val, back,
		       back == val ? "" : "  <- НЕ СОВПАЛО");
	}

out:
	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	return rc;
}
