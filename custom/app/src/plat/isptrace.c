/*
 * isptrace.c — трасса ЗАПИСЕЙ в регистры ISP, а не снимок состояния.
 *
 * Зачем. Сверка состояний исчерпана: 3216 регистров ISP и 2304 регистра
 * сенсора у стока и у нас совпадают (вся цветовая часть байт в байт), а
 * результат разный — у стока статистика цветности CMEAN живая, у нас
 * ровно 128. Значит дело не в значениях, а в ПОРЯДКЕ и МОМЕНТЕ записей
 * либо в шаге, которого у нас нет вовсе. Снимок этого не покажет.
 *
 * Как. Сток пишет регистры обычными записями в mmap(/dev/mem), без
 * системного вызова на каждую запись, поэтому перехватить их через
 * LD_PRELOAD нельзя: трапить нечего. Зато ту же физическую область можно
 * отобразить вторым процессом и часто опрашивать, записывая каждое
 * изменение. Это восстанавливает последовательность: что за чем и через
 * сколько миллисекунд от начала.
 *
 * Чего метод НЕ видит честно:
 *   - записи того же значения (регистр не изменился — изменения нет);
 *   - две записи в один регистр между соседними опросами (видно только
 *     последнюю);
 *   - точный момент: разрешение равно периоду опроса.
 * Поэтому трасса годится для ответа «в каком порядке настраивают» и
 * «что записано такого, чего у нас нет», но не для подсчёта числа
 * записей.
 *
 * Только чтение: ничего не пишет в регистры, безопасно поверх стока.
 *
 *   isptrace <секунд> [файл] [период_мкс] [--all-regs]
 *
 * По умолчанию пропускаются два свободно бегущих счётчика железа
 * (0x0114 и 0x1420): они меняются на каждом опросе и топят трассу.
 * --all-regs возвращает их.
 *
 * ВНИМАНИЕ: период опроса меньше ~500 мкс вешает камеру насмерть (опрос
 * соревнуется за шину с конвейером ISP). По умолчанию 2000 мкс.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>

/* Свободно бегущие счётчики железа: меняются на КАЖДОМ опросе и топят
 * трассу (14954 изменения за 20 с на простое, и все — эти два). К
 * настройке отношения не имеют, поэтому по умолчанию пропускаются;
 * ключ --all-regs возвращает их в трассу. */
static int skip_reg(unsigned off)
{
	return off == 0x0114 || off == 0x1420;
}

#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u
/* Трассируем всю область: интересует в том числе то, чего у нас нет. */
#define TRACE_LIMIT  ISP_REG_SIZE

/* Миллисекунды от начала трассы: монотонные часы, RTC на этой плате
 * не работает (всегда 1970), поэтому CLOCK_REALTIME не годится. */
static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
	const unsigned nreg = TRACE_LIMIT / 4;
	volatile uint32_t *regs;
	uint32_t *prev;
	FILE *out = stdout;
	long long t0, deadline;
	unsigned long polls = 0, events = 0;
	int secs = 10, fd;
	unsigned poll_us = 2000;
	int all_regs = 0;

	if (argc > 1)
		secs = atoi(argv[1]);
	if (secs <= 0)
		secs = 10;
	/* Третий аргумент — период опроса в микросекундах. Меньше 500 не
	 * даём: ниже этого начинается тот самый отказ. */
	if (argc > 3) {
		const long v = atol(argv[3]);

		poll_us = v < 500 ? 500 : (unsigned)v;
	}

	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "--all-regs"))
			all_regs = 1;

	if (argc > 2 && strcmp(argv[2], "--all-regs")) {
		out = fopen(argv[2], "w");
		if (!out) {
			fprintf(stderr, "isptrace: %s: %s\n", argv[2],
				strerror(errno));
			return 1;
		}
	}

	prev = calloc(nreg, sizeof *prev);
	if (!prev) {
		fprintf(stderr, "isptrace: нет памяти\n");
		return 1;
	}

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "isptrace: /dev/mem: %s\n", strerror(errno));
		return 1;
	}

	regs = mmap(NULL, ISP_REG_SIZE, PROT_READ, MAP_SHARED, fd,
		    ISP_REG_PHYS);
	if (regs == MAP_FAILED) {
		fprintf(stderr, "isptrace: mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	/* Исходное состояние: всё, что уже стоит в регистрах, считаем фоном
	 * и в трассу не пишем — иначе первый проход выдаст 3216 «событий». */
	for (unsigned i = 0; i < nreg; i++)
		prev[i] = regs[i];

	t0 = now_ms();
	deadline = t0 + (long long)secs * 1000;

	fprintf(out, "# трасса записей ISP, %d с, область 0x%x, шаг 4, опрос %u мкс\n",
		secs, TRACE_LIMIT, poll_us);
	fprintf(out, "# мс  регистр  было -> стало\n");

	while (now_ms() < deadline) {
		/* Пауза обязательна. Без неё плотный опрос соревнуется за шину
		 * с живым конвейером ISP и вешает камеру насмерть: SSH молчит,
		 * ping идёт искажённым, лечится только снятием питания
		 * (проверено на стоке, ~70 с до отказа). Разрешения в
		 * единицы миллисекунд для вопроса о ПОРЯДКЕ записей хватает:
		 * стоковая настройка занимает секунды. */
		usleep(poll_us);
		polls++;
		for (unsigned i = 0; i < nreg; i++) {
			const uint32_t v = regs[i];

			if (v == prev[i])
				continue;
			if (!all_regs && skip_reg(i * 4)) {
				prev[i] = v;   /* следим, но не печатаем */
				continue;
			}
			fprintf(out, "%6lld  %04x  %08x -> %08x\n",
				now_ms() - t0, i * 4, prev[i], v);
			prev[i] = v;
			events++;
		}
	}

	fprintf(out, "# опросов: %lu, изменений: %lu\n", polls, events);
	if (out != stdout)
		fclose(out);
	munmap((void *)regs, ISP_REG_SIZE);
	close(fd);
	free(prev);
	return 0;
}
