/* wdog — feeds the /dev/watchdog timer and watches that the camera is capturing. A separate program, not part of vrec:
 * the camera used to hang without vrec running too, and during its restarts there would be no one to feed it.
 *
 *   wdog [-t s] [-a s] [-c file] [-n times] [-r command] [-w device] [-s file] [-f file]
 *     -t 16   timer period, s; twice as long passes before the reset, see below
 *     -a 300  how many seconds the application may give no frames; in that time run.sh exhausts its attempts
 *     -c      counter of reboots caused by frames, on the SD card; without it the -n limit will not survive a reboot
 *     -n 3    that many such reboots in a row, after that only feed: a broken sensor is not cured by rebooting,
 *             and one needs to reach the camera over SSH
 *     -r      what to reboot with
 *     -w -s -f  device, vrec state, "application must be running" flag (set by run.sh) — for testing
 *
 * WHAT IS CAUGHT
 *   kernel or processes stalled   nobody writes to the device — the hardware resets the camera;
 *   no frames                     normal reboot with the -r command; we stop feeding meanwhile, so a hung
 *                                 reboot is finished off by the hardware too.
 *
 * TWICE -t PASSES BEFORE THE RESET: on the first expiry the timer raises an interrupt (the driver does not handle it), on
 * the second it resets. The period can only be 2^n us: 16.8, 33.5, 67 s, the nearest one not below -t is taken. Measured: -t 30 —
 * reset ~69 s after kill -9. The fh_wdt source is OpenIPC/linux, branch fullhan-fh8852v200; it also has a mode where the
 * device is fed by a kernel timer and the hardware waits 2 s, but the kernel of this camera is built with the other one: only we write.
 *
 * SIGINT — disarm: close with 'V', after that the kernel feeds the timer itself. We do not listen for SIGTERM: init sends it on reboot,
 * and the timer must survive it. After SIGKILL the camera will reset.
 *
 * Memory is locked, the SD card is not read in the loop: otherwise a dead card or lack of memory would stop us too.
 * Messages go to /dev/kmsg, from there klogd carries them to syslog and to the card.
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
#define FRESH_S 40		/* vrec writes its state every 10 s */
#define GOOD_S 600		/* this many in a row with frames — zero the reboot counter */
#define REBOOT_S 33		/* timer period for a normal reboot: reset after 67 s */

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

/* The process and main pipeline fields come first in vrec.json (status.c), so the first occurrence is taken. */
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
	/* Waits for the recordings partition: the state is written only once, and a reboot will not bring the card back. */
	if (strstr(b, "\"state\":\"waiting\""))
		return kill((pid_t)num(b, "\"pid\":"), 0) == 0;
	return strstr(b, "\"state\":\"running\"") && num(b, "\"fps\":") > 0 && t - num(b, "\"updated\":") < FRESH_S;
}

static int count_read(const char *path)
{
	char b[16];

	return path && slurp(path, b, sizeof b) > 0 ? atoi(b) : 0;
}

/* 0 — written. If it was not, the limit would not work and the camera would reboot endlessly. */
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
		signal(SIGCHLD, SIG_DFL);	/* ignoring is carried through exec, and the shell would not wait for its commands */
		signal(SIGTERM, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (pid < 0)
		say("fork: %s, waiting for the hardware reset", strerror(errno));
	for (;;)			/* no more feeding */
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
		fprintf(stderr, "wdog: -t must be at least %d, -a greater than zero\n", 2 * FEED_S);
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
		sleep(FEED_S);		/* the signal interrupts */
	}
	(void)!write(fd, "V", 1);
	close(fd);
	say("disarmed");
	return 0;
}
