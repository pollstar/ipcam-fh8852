/* ioctl interception for the stock ipcam: we take the reference sequence of commands to
 * /dev/isp. Attached via LD_PRELOAD, changes nothing — only writes a log.
 *
 * Why: libispcore from OpenIPC (V1.1.0.P12) does not agree with the driver (V1.1.1 17.0.x), and
 * it will have to be bypassed with our own ioctls. The model of a correct exchange is ipcam itself, which works
 * normally with this driver.
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>
#include <unistd.h>

#define IOC_NR(c)    ((unsigned)((c) & 0xff))
#define IOC_TYPE(c)  ((unsigned)(((c) >> 8) & 0xff))
#define IOC_SIZE(c)  ((unsigned)(((c) >> 16) & 0x3fff))
#define IOC_DIR(c)   ((unsigned)((c) >> 30))

static int (*real_ioctl)(int, unsigned long, ...);
static FILE *log_fp;
static unsigned seq;

static const char *fd_dev(int fd)
{
    static char buf[64];
    char link[32];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    const ssize_t n = readlink(link, buf, sizeof buf - 1);
    if (n <= 0)
        return "?";
    buf[n] = 0;
    return buf;
}

int ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    va_start(ap, request);
    void *const arg = va_arg(ap, void *);
    va_end(ap);

    if (!real_ioctl)
        real_ioctl = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
    if (!log_fp) {
        log_fp = fopen("/tmp/ispspy.log", "w");
        if (!log_fp)
            log_fp = stderr;
        setvbuf(log_fp, NULL, _IOLBF, 0);
    }

    /* A copy of the argument BEFORE the call: for write commands what was sent matters. */
    uint32_t before[16];
    const unsigned words = IOC_SIZE(request) / 4 > 16 ? 16 : IOC_SIZE(request) / 4;
    if (arg && words)
        memcpy(before, arg, words * 4);

    const int rc = real_ioctl(fd, request, arg);

    const char *dev = fd_dev(fd);
    if (strstr(dev, "/dev/isp") || strstr(dev, "/dev/media_process")) {
        fprintf(log_fp, "%04u %s 0x%08lx t='%c' nr=%-3u sz=%-3u dir=%u rc=%d",
                ++seq, dev, request, (char)IOC_TYPE(request), IOC_NR(request),
                IOC_SIZE(request), IOC_DIR(request), rc);
        if (arg && words) {
            fprintf(log_fp, " in:");
            for (unsigned i = 0; i < words; i++)
                fprintf(log_fp, " %08x", before[i]);
            const uint32_t *a = (const uint32_t *)arg;
            int changed = 0;
            for (unsigned i = 0; i < words; i++)
                if (a[i] != before[i]) { changed = 1; break; }
            if (changed) {
                fprintf(log_fp, " out:");
                for (unsigned i = 0; i < words; i++)
                    fprintf(log_fp, " %08x", a[i]);
            }
        }
        fputc('\n', log_fp);
    }
    return rc;
}
