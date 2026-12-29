/*
 * hal_ptz.c — motors of the ST426-8M pan/tilt platform through motor.ko.
 *
 * The driver (GPL, vermagic 4.9.129) creates /dev/motor-0 (pan) and /dev/motor-1 (tilt). Decompiled in full,
 * the calls are the same as in the stock ipcam (p_ptz_init and neighbours; doc/stock-firmware.md → "PTZ: the motor.ko driver").
 *
 * How it works:
 *   — travel is asynchronous: an ioctl arms an hrtimer, which switches the four windings every period (half-step, 8 phases).
 *     On arrival the windings are de-energised and the "moving" flag is cleared;
 *   — the position counter is kept by the kernel, it survives a vrec restart. Downwards travel stops at 0, upwards at the limit
 *     MOTOR_SET_MAX_STEP. While the limit is not set it is 0, and the motor will not go up at all;
 *   — on a normally standing camera the counter grows to the right and upwards, as required by the HAL. An upside-down installation
 *     is accounted for by rotate=1: it rotates the frame (hal_video.c) and swaps the directions (cgi-bin/api);
 *   — the "moving" flag is the enable field: the stop command clears it at once, while the motor stops at the next tick.
 *
 * The text interface (write) is not used: the limit cannot be set through it, and it has no period checks.
 */
#define LOG_TAG "ptz"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "core/log.h"
#include "hal/hal_ptz.h"

struct motor_gpio { int pin[4]; };
struct motor_drv {
    int enable;
    int reverse;                        /* 1 — counter goes down */
    int period_ns;                      /* 100000..10000000, otherwise EINVAL */
    int steps;
};

#define MOTOR_SET_GPIO        _IOW('m', 0xa1, struct motor_gpio)
#define MOTOR_SET_DRV_CONFIG  _IOW('m', 0xa3, struct motor_drv)
#define MOTOR_GET_IS_MOVING   _IOR('m', 0xa5, int)
#define MOTOR_SET_MAX_STEP    _IOW('m', 0xa6, int)
#define MOTOR_GET_CURRENT_POS _IOR('m', 0xa7, int)
#define MOTOR_SET_CURRENT_POS _IOW('m', 0xa9, int)

/* Winding pins are from p_ptz_init of stock. The order matters: it is the phase order. */
static const struct motor_gpio pins[PTZ_AXES] = {
    [PTZ_PAN]  = { { 38, 37, 42, 41 } },
    [PTZ_TILT] = { { 0, 1, 2, 3 } },
};

/*
 * Step period. The unit of hal_ptz_cfg.period is 0.1 ms, it refers to pan; tilt is slower in the same proportion as
 * in stock (6.5 ms − 0.5 ms × speed: pan 9 → 2 ms, tilt 6 → 3.5 ms). Stock never goes faster than 1.5 ms.
 */
#define UNIT_NS     100000
#define PERIOD_MIN  15
#define PERIOD_MAX  57                  /* tilt is then 9.98 ms — at the driver limit */

static int fd[PTZ_AXES] = { -1, -1 };
static int period_ns[PTZ_AXES];
static int fresh;                       /* the pins have not been assigned before us: the position is unknown to the kernel */

static void msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

static int drv(int axis, int enable, int steps)
{
    struct motor_drv d = { enable, steps < 0, period_ns[axis], steps < 0 ? -steps : steps };

    return ioctl(fd[axis], MOTOR_SET_DRV_CONFIG, &d) ? -1 : 0;
}

/* Whether the pins are assigned: reading the device gives "gpio×4,enable,reverse,period,steps", zeros before assignment. */
static int pins_set(int axis)
{
    char buf[100];
    int p[4] = { 0 }, n = pread(fd[axis], buf, sizeof(buf) - 1, 0);

    if (n <= 0)
        return 0;
    buf[n] = 0;
    return sscanf(buf, "%d,%d,%d,%d", &p[0], &p[1], &p[2], &p[3]) == 4 && !memcmp(p, pins[axis].pin, sizeof(p));
}

int hal_ptz_init(const struct hal_ptz_cfg *c)
{
    int period = c->period < PERIOD_MIN ? PERIOD_MIN : c->period > PERIOD_MAX ? PERIOD_MAX : c->period;
    const int max[PTZ_AXES] = { c->pan_steps, c->tilt_steps };
    int e;

    if (period != c->period)
        msg("период шага %d вне %d..%d, взят %d", c->period, PERIOD_MIN, PERIOD_MAX, period);
    period_ns[PTZ_PAN] = period * UNIT_NS;
    period_ns[PTZ_TILT] = period * UNIT_NS / 4 * 7;
    fresh = 0;

    for (int a = 0; a < PTZ_AXES; a++) {
        char path[32];

        snprintf(path, sizeof(path), "/dev/motor-%d", a);
        if ((fd[a] = open(path, O_RDWR | O_CLOEXEC)) < 0) {
            e = errno;
            msg("%s: %s (загружен ли motor.ko?)", path, strerror(e));
            goto fail;
        }
        if (!pins_set(a)) {
            fresh = 1;
            if (ioctl(fd[a], MOTOR_SET_GPIO, &pins[a])) {
                e = errno;
                msg("%s: выводы не назначены: %s (подробности в dmesg)", path, strerror(e));
                goto fail;
            }
        }
        /* The previous vrec may have died on the move, then the motor is still going. */
        if (ioctl(fd[a], MOTOR_SET_MAX_STEP, &max[a]) || hal_ptz_stop(a)) {
            e = errno;
            msg("%s: настройка: %s", path, strerror(e));
            goto fail;
        }
    }
    return 0;
fail:
    hal_ptz_deinit();
    errno = e;
    return -1;
}

void hal_ptz_deinit(void)
{
    for (int a = 0; a < PTZ_AXES; a++)
        if (fd[a] >= 0) {
            hal_ptz_stop(a);
            close(fd[a]);
            fd[a] = -1;
        }
}

int hal_ptz_move(int axis, int steps)
{
    return drv(axis, 1, steps);
}

int hal_ptz_stop(int axis)
{
    if (drv(axis, 0, 0))
        return -1;
    usleep(period_ns[axis] / 1000 * 2);     /* the last timer tick: it is what de-energises the windings */
    return 0;
}

int hal_ptz_moving(int axis)
{
    int v;

    return ioctl(fd[axis], MOTOR_GET_IS_MOVING, &v) ? -1 : !!v;
}

int hal_ptz_pos(int axis, int *pos)
{
    return ioctl(fd[axis], MOTOR_GET_CURRENT_POS, pos) ? -1 : 0;
}

int hal_ptz_set_pos(int axis, int pos)
{
    return ioctl(fd[axis], MOTOR_SET_CURRENT_POS, &pos) ? -1 : 0;
}

int hal_ptz_needs_homing(void)
{
    return fresh;
}
