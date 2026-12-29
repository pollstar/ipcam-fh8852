/* Guard: tears down the video pipeline after a vrec that died without managing to (kill -9, out of memory, crash).
 *
 * WHY. When a process is killed, the kernel closes its files, and the vendor drivers tear down while the sensor is still sending
 * frames. An interrupt lands in a half-freed driver and the kernel crashes (on the camera, one time in four).
 * A killed process can no longer stop the sensor, so a second one is needed.
 *
 * HOW. The guard is split off by fork before the video devices are opened and does nothing but wait on a socket. Before
 * starting the sensor vrec hands it copies of the descriptors (SCM_RIGHTS). The driver calls release only when the last
 * copy is closed, so the death of vrec by itself tears nothing down. The guard sees the socket break, stops the sensor over
 * I2C, waits for the frames already begun and closes the devices in the same order as a normal shutdown.
 *
 * On a normal shutdown vrec first stops the sensor itself and asks the guard to release the copies: otherwise the close in
 * vrec would not be the last one.
 *
 * RESTART. Teardown takes ~5 s, and run.sh brings vrec up again after the same 5 s. The devices must not be opened
 * too early: the count will not reach zero and the driver will stay in the old state. So vrec and the guard hold a
 * shared file lock (flock survives fork and is released when both have exited), and the new vrec waits for it.
 *
 * LIMITATIONS IN THE GUARD. fork comes from a multithreaded process, so there are only system calls here: no malloc,
 * no stdio — their locks could have been held by another thread.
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
#define LOCK_WAIT_MS 20000		/* teardown ~5 s, with margin */
#define QUIET_US 100000			/* let the begun frames arrive */
#define TEARDOWN_MAX_S 30		/* guard is hung — let the kernel close it: it will be no worse than without it */
#define MAX_FDS 16
#define NAME "vguard"

/* Closing order: the network first — while the guard waited for frames its last pass (~85 ms) ended, and the frame and
 * weight memory is still intact; media_process after /dev/isp (media_consumers.c), frame memory last. */
static const char *const devs[] = {
	"/dev/nna", "/dev/isp", "/dev/enc", "/dev/jpeg", "/dev/bgm", "/dev/media_process", "/dev/vmm_userdev",
};
#define NDEVS (sizeof(devs) / sizeof(devs[0]))

struct msg_arm {
	char op;			/* 'A' take copies, 'D' release */
	unsigned char rank[MAX_FDS];	/* descriptor's place in devs[] */
};

static int sock = -1, lock_fd = -1;
static pid_t child;

/* ---------- guard ---------- */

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
			break;			/* vrec exited or was killed */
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
	/* Own name in ps. pidof vrec still finds both processes: busybox also matches the executable. */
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
			fputs("video is still being torn down after the previous vrec, waiting\n", stderr);
		if (ms >= LOCK_WAIT_MS || (stop && *stop)) {
			fputs("video devices are busy\n", stderr);
			close(lock_fd);
			lock_fd = -1;
			return -1;
		}
		usleep(100000);
	}
	return 0;
}

/* -1 — devices are busy, video must not be started. Failed to split off the guard — 0: video matters more. */
int video_guard_start(volatile sig_atomic_t *stop)
{
	struct timeval tv = { 2, 0 };
	int sv[2];

	if (lock_fd >= 0)
		return 0;
	if (lock_take(stop) < 0)
		return -1;
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) {
		perror("guard: socketpair");
		return 0;
	}
	child = fork();
	if (child == 0)
		guard_child(sv[1]);
	close(sv[1]);
	if (child < 0) {
		perror("guard: fork");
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
		fprintf(stderr, "guard does not answer: %s\n", strerror(errno));
		kill(child, SIGKILL);		/* otherwise it takes the socket break for the death of vrec and stops the sensor */
		video_guard_end();
		return -1;
	}
	return 0;
}

/* Descriptors are looked up via /proc/self/fd: some are opened by foreign modules (libvmm), and /dev/isp and /dev/enc are opened twice. */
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

/* Call after disarm: the guard would take the remaining copies for a crash. */
void video_guard_end(void)
{
	if (sock >= 0)
		close(sock);
	sock = -1;
	if (child > 0)
		waitpid(child, NULL, WNOHANG);
	child = 0;
}
