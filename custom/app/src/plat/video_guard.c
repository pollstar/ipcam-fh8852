/* Сторож: разбирает видеотракт за vrec, который умер, не успев этого сделать (kill -9, нехватка памяти, сбой).
 *
 * ЗАЧЕМ. Когда процесс убит, его файлы закрывает ядро, и вендорские драйверы разбираются, пока сенсор ещё шлёт
 * кадры. Прерывание попадает в наполовину освобождённый драйвер, и ядро падает (на камере — раз из четырёх).
 * Убитый процесс остановить сенсор уже не может, поэтому нужен второй.
 *
 * КАК. Сторож отделяется fork'ом до открытия видеоустройств и ничего не делает, только ждёт на сокете. Перед пуском
 * сенсора vrec передаёт ему копии дескрипторов (SCM_RIGHTS). Драйвер зовёт release, лишь когда закрыта последняя
 * копия, поэтому смерть vrec сама ничего не разбирает. Сторож видит обрыв сокета, останавливает сенсор по I2C, ждёт
 * уже начатые кадры и закрывает устройства в том же порядке, что и штатная остановка.
 *
 * При штатной остановке vrec сначала останавливает сенсор сам и просит сторожа отпустить копии: иначе закрытие в
 * vrec не было бы последним.
 *
 * ПЕРЕЗАПУСК. Разборка занимает ~5 с, а run.sh поднимает vrec снова через те же 5 с. Открыть устройства раньше
 * времени нельзя: счётчик не дойдёт до нуля, и драйвер останется в старом состоянии. Поэтому vrec и сторож держат
 * общую блокировку файла (flock переживает fork и снимается, когда вышли оба), и новый vrec её дожидается.
 *
 * ОГРАНИЧЕНИЯ В СТОРОЖЕ. fork идёт из многопоточного процесса, поэтому здесь только системные вызовы: ни malloc,
 * ни stdio — их замки мог держать другой поток.
 */
#define _GNU_SOURCE			/* program_invocation_name */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "isp_sensor.h"
#include "video_guard.h"

#define LOCK_PATH "/tmp/vrec.video.lock"
#define LOCK_WAIT_MS 20000		/* разборка ~5 с, с запасом */
#define QUIET_US 100000			/* дойти начатым кадрам */
#define TEARDOWN_MAX_S 30		/* сторож завис — пусть его закроет ядро: хуже, чем без него, не будет */
#define MAX_FDS 16
#define NAME "vguard"

/* Порядок закрытия: сеть первой — пока сторож ждал кадры, её последний прогон (~85 мс) закончился, а память кадра
 * и весов ещё цела; media_process после /dev/isp (media_consumers.c), память кадров последней. */
static const char *const devs[] = {
	"/dev/nna", "/dev/isp", "/dev/enc", "/dev/jpeg", "/dev/bgm", "/dev/media_process", "/dev/vmm_userdev",
};
#define NDEVS (sizeof(devs) / sizeof(devs[0]))

struct msg_arm {
	char op;			/* 'A' взять копии, 'D' отпустить */
	unsigned char rank[MAX_FDS];	/* место дескриптора в devs[] */
};

static int sock = -1, lock_fd = -1;
static pid_t child;

/* ---------- сторож ---------- */

#define SAY(s) ((void)!write(2, "[" NAME "] " s "\n", sizeof("[" NAME "] " s "\n") - 1))

static void drop(int *fds, const unsigned char *rank, int *n)
{
	unsigned r;
	int i;

	for (r = 0; r < NDEVS; r++)
		for (i = 0; i < *n; i++)
			if (rank[i] == r)
				close(fds[i]);
	*n = 0;
}

static void guard_main(int s)
{
	int fds[MAX_FDS], n = 0;
	unsigned char rank[MAX_FDS];

	for (;;) {
		union {
			struct cmsghdr h;
			char b[CMSG_SPACE(sizeof(int) * MAX_FDS)];
		} c;
		struct msg_arm m;
		struct iovec io = { &m, sizeof m };
		struct msghdr h = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = &c, .msg_controllen = sizeof c };
		struct cmsghdr *cm;
		ssize_t got = recvmsg(s, &h, 0);

		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;			/* vrec вышел или убит */
		drop(fds, rank, &n);
		cm = CMSG_FIRSTHDR(&h);
		if (m.op == 'A' && cm && cm->cmsg_type == SCM_RIGHTS) {
			n = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
			memcpy(fds, CMSG_DATA(cm), n * sizeof(int));
			memcpy(rank, m.rank, sizeof rank);
		}
		(void)!send(s, &m.op, 1, MSG_NOSIGNAL);
	}
	if (!n)
		_exit(0);
	alarm(TEARDOWN_MAX_S);
	SAY("vrec died with video running: stopping the sensor");
	if (cv2003_stream_off() < 0)
		SAY("sensor did not answer");
	usleep(QUIET_US);
	drop(fds, rank, &n);
	SAY("video devices closed");
	_exit(0);
}

static void guard_child(int s)
{
	size_t len = strlen(program_invocation_name);
	int fd;

	setsid();
	signal(SIGTERM, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	signal(SIGUSR1, SIG_IGN);
	signal(SIGUSR2, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGALRM, SIG_DFL);
	/* Своё имя в ps. pidof vrec всё равно находит оба процесса: busybox сверяет и исполняемый файл. */
	prctl(PR_SET_NAME, NAME);
	if (len >= sizeof(NAME) - 1) {
		memset(program_invocation_name, 0, len);
		memcpy(program_invocation_name, NAME, sizeof(NAME) - 1);
	}
	fd = open("/proc/self/oom_score_adj", O_WRONLY);
	if (fd >= 0) {
		(void)!write(fd, "-1000", 5);
		close(fd);
	}
	for (fd = 3; fd < 1024; fd++)
		if (fd != s && fd != lock_fd)
			close(fd);
	guard_main(s);
}

/* ---------- vrec ---------- */

static int lock_take(volatile sig_atomic_t *stop)
{
	int ms;

	lock_fd = open(LOCK_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock_fd < 0) {
		fprintf(stderr, "%s: %s\n", LOCK_PATH, strerror(errno));
		return -1;
	}
	for (ms = 0; flock(lock_fd, LOCK_EX | LOCK_NB) != 0; ms += 100) {
		if (ms == 0)
			fputs("видео ещё разбирается за прошлым vrec, жду\n", stderr);
		if (ms >= LOCK_WAIT_MS || (stop && *stop)) {
			fputs("видеоустройства заняты\n", stderr);
			close(lock_fd);
			lock_fd = -1;
			return -1;
		}
		usleep(100000);
	}
	return 0;
}

/* -1 — устройства заняты, видео пускать нельзя. Не вышло отделить сторожа — 0: видео важнее. */
int video_guard_start(volatile sig_atomic_t *stop)
{
	struct timeval tv = { 2, 0 };
	int sv[2];

	if (lock_fd >= 0)
		return 0;
	if (lock_take(stop) < 0)
		return -1;
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) {
		perror("сторож: socketpair");
		return 0;
	}
	child = fork();
	if (child == 0)
		guard_child(sv[1]);
	close(sv[1]);
	if (child < 0) {
		perror("сторож: fork");
		close(sv[0]);
		return 0;
	}
	sock = sv[0];
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	return 0;
}

static int ask(struct msghdr *h)
{
	char ack;

	if (sendmsg(sock, h, MSG_NOSIGNAL) < 0 || recv(sock, &ack, 1, 0) != 1) {
		fprintf(stderr, "сторож не отвечает: %s\n", strerror(errno));
		kill(child, SIGKILL);		/* иначе обрыв сокета он примет за смерть vrec и остановит сенсор */
		video_guard_end();
		return -1;
	}
	return 0;
}

/* Дескрипторы ищутся по /proc/self/fd: часть открывают чужие модули (libvmm), и /dev/isp с /dev/enc открыты дважды. */
int video_guard_arm(void)
{
	union {
		struct cmsghdr h;
		char b[CMSG_SPACE(sizeof(int) * MAX_FDS)];
	} c;
	struct msg_arm m = { .op = 'A' };
	struct iovec io = { &m, sizeof m };
	struct msghdr h = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = &c };
	int fds[MAX_FDS], n = 0, fd;
	unsigned r;

	if (sock < 0)
		return -1;
	for (fd = 3; fd < 1024 && n < MAX_FDS; fd++) {
		char link[32], path[64];
		ssize_t len;

		snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
		len = readlink(link, path, sizeof path - 1);
		if (len <= 0)
			continue;
		path[len] = 0;
		for (r = 0; r < NDEVS; r++)
			if (!strcmp(path, devs[r])) {
				m.rank[n] = r;
				fds[n++] = fd;
				break;
			}
	}
	if (!n)
		return -1;
	memset(&c, 0, sizeof c);
	h.msg_controllen = CMSG_SPACE(sizeof(int) * n);
	c.h.cmsg_level = SOL_SOCKET;
	c.h.cmsg_type = SCM_RIGHTS;
	c.h.cmsg_len = CMSG_LEN(sizeof(int) * n);
	memcpy(CMSG_DATA(&c.h), fds, sizeof(int) * n);
	return ask(&h);
}

void video_guard_disarm(void)
{
	struct msg_arm m = { .op = 'D' };
	struct iovec io = { &m, sizeof m };
	struct msghdr h = { .msg_iov = &io, .msg_iovlen = 1 };

	if (sock >= 0)
		ask(&h);
}

/* Звать после disarm: оставшиеся копии сторож принял бы за аварию. */
void video_guard_end(void)
{
	if (sock >= 0)
		close(sock);
	sock = -1;
	if (child > 0)
		waitpid(child, NULL, WNOHANG);
	child = 0;
}
