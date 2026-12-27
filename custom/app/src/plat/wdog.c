/* wdog — кормит сторожевой таймер /dev/watchdog и следит, что камера снимает. Отдельная программа, а не часть vrec:
 * камера зависала и без запущенного vrec, а при его перезапусках кормить было бы некому.
 *
 *   wdog [-t с] [-a с] [-c файл] [-n раз] [-r команда] [-w устройство] [-s файл] [-f файл]
 *     -t 16   срок таймера, с; до сброса проходит вдвое больше, см. ниже
 *     -a 300  сколько секунд приложение может не давать кадров; run.sh за это время исчерпает свои попытки
 *     -c      счётчик перезагрузок из-за кадров, на карте; без него предел -n не переживёт перезагрузку
 *     -n 3    столько таких перезагрузок подряд, дальше только кормить: сломанный сенсор перезагрузкой не лечится,
 *             а по SSH на камеру надо попадать
 *     -r      чем перезагружать
 *     -w -s -f  устройство, состояние vrec, признак «приложение должно работать» (его ставит run.sh) — для проверки
 *
 * ЧТО ЛОВИТСЯ
 *   ядро или процессы встали   никто не пишет в устройство — железо сбрасывает камеру;
 *   кадров нет                 штатная перезагрузка командой -r; кормить при этом перестаём, так что зависшую
 *                              перезагрузку тоже закончит железо.
 *
 * ДО СБРОСА ПРОХОДИТ ВДВОЕ БОЛЬШЕ -t: на первом истечении таймер даёт прерывание (драйвер его не обрабатывает), на
 * втором — сброс. Срок бывает только 2^n мкс: 16.8, 33.5, 67 с, берётся ближайший не меньше -t. Измерено: -t 30 —
 * сброс через ~69 с после kill -9. Исходник fh_wdt — OpenIPC/linux, ветка fullhan-fh8852v200; он умеет и режим, где
 * устройство кормит таймер ядра, а железо ждёт 2 с, но в ядре этой камеры собран другой: пишем только мы.
 *
 * SIGINT — снять: закрыть с 'V', дальше таймер кормит само ядро. SIGTERM не слушаем: его шлёт init при перезагрузке,
 * и таймер должен её пережить. После SIGKILL камера сбросится.
 *
 * Память закреплена, карта в цикле не читается: иначе умершая карта или нехватка памяти остановили бы и нас.
 * Сообщения — в /dev/kmsg, оттуда klogd уносит их в syslog и на карту.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/watchdog.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define FEED_S 5
#define FRESH_S 40		/* vrec пишет состояние раз в 10 с */
#define GOOD_S 600		/* столько подряд с кадрами — счётчик перезагрузок обнулить */
#define REBOOT_S 33		/* срок таймера на штатную перезагрузку: сброс через 67 с */

static volatile sig_atomic_t quit;
static int kmsg = -1;

static void on_int(int sig)
{
	(void)sig;
	quit = 1;
}

static void say(const char *fmt, ...)
{
	char b[256] = "<4>wdog: ";
	int n = strlen(b);
	va_list ap;

	va_start(ap, fmt);
	n += vsnprintf(b + n, sizeof b - n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof b - 2)
		n = sizeof b - 2;
	b[n++] = '\n';
	(void)!write(kmsg >= 0 ? kmsg : 2, b, n);
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int slurp(const char *path, char *b, int size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC), n;

	if (fd < 0)
		return -1;
	n = read(fd, b, size - 1);
	close(fd);
	b[n > 0 ? n : 0] = 0;
	return n;
}

/* Поля процесса и основного конвейера в vrec.json идут первыми (status.c), поэтому берётся первое вхождение. */
static double num(const char *b, const char *key)
{
	const char *p = strstr(b, key);

	return p ? atof(p + strlen(key)) : 0;
}

static int app_ok(const char *status, double t)
{
	char b[1024];

	if (slurp(status, b, sizeof b) <= 0)
		return 0;
	/* Ждёт раздел записей: состояние пишет один раз, а перезагрузка карту не вернёт. */
	if (strstr(b, "\"state\":\"waiting\""))
		return kill((pid_t)num(b, "\"pid\":"), 0) == 0;
	return strstr(b, "\"state\":\"running\"") && num(b, "\"fps\":") > 0 && t - num(b, "\"updated\":") < FRESH_S;
}

static int count_read(const char *path)
{
	char b[16];

	return path && slurp(path, b, sizeof b) > 0 ? atoi(b) : 0;
}

/* 0 — записано. Не записалось — предел не сработает, и камера перезагружалась бы без конца. */
static int count_write(const char *path, int n)
{
	char b[16];
	int fd, len = snprintf(b, sizeof b, "%d\n", n), rc;

	if (!path)
		return -1;
	if (!n)
		return unlink(path);
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return -1;
	rc = write(fd, b, len) == len && fsync(fd) == 0 ? 0 : -1;
	close(fd);
	return rc;
}

static void timeout_set(int fd, int s)
{
	if (ioctl(fd, WDIOC_SETTIMEOUT, &s) < 0)
		say("SETTIMEOUT %d: %s", s, strerror(errno));
}

static void reboot_now(int fd, const char *cmd)
{
	pid_t pid;

	timeout_set(fd, REBOOT_S);
	(void)!write(fd, "\n", 1);
	pid = fork();
	if (pid == 0) {
		struct sched_param sp = { 0 };

		sched_setscheduler(0, SCHED_OTHER, &sp);
		signal(SIGCHLD, SIG_DFL);	/* игнорирование переходит через exec, и шелл не дождался бы своих команд */
		signal(SIGTERM, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (pid < 0)
		say("fork: %s, waiting for the hardware reset", strerror(errno));
	for (;;)			/* больше не кормим */
		pause();
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/watchdog", *status = "/tmp/vrec.json", *want = "/tmp/app.want";
	const char *cntfile = NULL, *cmd = "sync; reboot";
	struct sched_param sp = { .sched_priority = 1 };
	int beat = 16, dead = 300, max = 3, count, fd, o, gave_up = 0;
	double bad = 0, good = 0, t;

	while ((o = getopt(argc, argv, "t:a:c:n:r:w:s:f:")) != -1)
		switch (o) {
		case 't': beat = atoi(optarg); break;
		case 'a': dead = atoi(optarg); break;
		case 'c': cntfile = optarg; break;
		case 'n': max = atoi(optarg); break;
		case 'r': cmd = optarg; break;
		case 'w': dev = optarg; break;
		case 's': status = optarg; break;
		case 'f': want = optarg; break;
		default: return 2;
		}
	if (beat < 2 * FEED_S || dead <= 0) {
		fprintf(stderr, "wdog: -t не меньше %d, -a больше нуля\n", 2 * FEED_S);
		return 2;
	}
	signal(SIGTERM, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_IGN);
	signal(SIGINT, on_int);

	kmsg = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	fd = open(dev, O_WRONLY | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "wdog: %s: %s\n", dev, strerror(errno));
		say("%s: %s", dev, strerror(errno));
		return 1;
	}
	timeout_set(fd, beat);
	if (mlockall(MCL_CURRENT | MCL_FUTURE) < 0)
		say("mlockall: %s", strerror(errno));
	if (sched_setscheduler(0, SCHED_FIFO, &sp) < 0)
		say("SCHED_FIFO: %s", strerror(errno));
	o = open("/proc/self/oom_score_adj", O_WRONLY);
	if (o >= 0) {
		(void)!write(o, "-1000", 5);
		close(o);
	}
	count = count_read(cntfile);
	say("%s armed, reset after ~%d s; no frames for %d s - reboot (%d of %d used)", dev, 2 * beat, dead, count, max);

	while (!quit) {
		(void)!write(fd, "\n", 1);
		t = now();
		if (access(want, F_OK) != 0) {
			bad = good = 0;
		} else if (app_ok(status, t)) {
			bad = 0;
			gave_up = 0;
			if (!good)
				good = t;
			if (count && t - good >= GOOD_S) {
				count = 0;
				count_write(cntfile, 0);
				say("frames are back, reboot counter cleared");
			}
		} else {
			good = 0;
			if (!bad)
				bad = t;
			if (t - bad >= dead && !gave_up) {
				if (count >= max) {
					say("no frames for %d s, %d reboots did not help: staying up", dead, count);
					gave_up = 1;
				} else if (count_write(cntfile, count + 1) < 0) {
					say("no frames for %d s, reboot counter not writable: staying up", dead);
					gave_up = 1;
				} else {
					say("no frames for %d s: reboot %d of %d", dead, count + 1, max);
					reboot_now(fd, cmd);
				}
			}
		}
		sleep(FEED_S);		/* сигнал прерывает */
	}
	(void)!write(fd, "V", 1);
	close(fd);
	say("disarmed");
	return 0;
}
