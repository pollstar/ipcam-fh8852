/*
 * hal_ptz.c — моторы поворотной платформы ST426-8M через motor.ko.
 *
 * Драйвер (GPL, vermagic 4.9.129) заводит /dev/motor-0 (pan) и /dev/motor-1 (tilt). Декомпилирован целиком,
 * вызовы те же, что у стокового ipcam (p_ptz_init и соседи; README → «PTZ: драйвер motor.ko»).
 *
 * Как он работает:
 *   — ход асинхронный: ioctl взводит hrtimer, тот на каждый период переключает четыре обмотки (полушаг, 8 тактов).
 *     Дошёл — обмотки обесточены, признак «едет» снят;
 *   — счётчик положения ведёт ядро, он переживает перезапуск vrec. Вниз ход обрывается на 0, вверх — на пределе
 *     MOTOR_SET_MAX_STEP. Пока предел не задан, он 0, и вверх мотор не поедет вовсе;
 *   — признак «едет» — это поле enable: команда остановки снимает его сразу, а мотор встаёт на следующем такте.
 *
 * Текстовый интерфейс (write) не используется: предел через него не задать, проверок периода в нём нет.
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
    int reverse;                        /* 1 — счётчик вниз */
    int period_ns;                      /* 100000..10000000, иначе EINVAL */
    int steps;
};

#define MOTOR_SET_GPIO        _IOW('m', 0xa1, struct motor_gpio)
#define MOTOR_SET_DRV_CONFIG  _IOW('m', 0xa3, struct motor_drv)
#define MOTOR_GET_IS_MOVING   _IOR('m', 0xa5, int)
#define MOTOR_SET_MAX_STEP    _IOW('m', 0xa6, int)
#define MOTOR_GET_CURRENT_POS _IOR('m', 0xa7, int)
#define MOTOR_SET_CURRENT_POS _IOW('m', 0xa9, int)

/* Выводы обмоток — из p_ptz_init стока. Порядок важен: это порядок фаз. */
static const struct motor_gpio pins[PTZ_AXES] = {
    [PTZ_PAN]  = { { 38, 37, 42, 41 } },
    [PTZ_TILT] = { { 0, 1, 2, 3 } },
};

/*
 * Счётчик драйвера у pan растёт влево, а положение в HAL — вправо (от левого упора), поэтому pan пересчитывается:
 * положение = полный ход − счётчик. Tilt растёт вверх, как и нужно. Это для камеры, стоящей нормально; снято по
 * кадрам 2026-12-26 на перевёрнутой, где обе стороны наоборот. Перевёрнутую установку учитывает rotate=1 (cgi-bin/api).
 */
static const int inverted[PTZ_AXES] = { [PTZ_PAN] = 1, [PTZ_TILT] = 0 };

/*
 * Период шага. Единица hal_ptz_cfg.period — 0.1 мс, она относится к pan; tilt медленнее в том же отношении, что у
 * стока (6.5 мс − 0.5 мс × скорость: pan 9 → 2 мс, tilt 6 → 3.5 мс). Быстрее 1.5 мс сток не ездит никогда.
 */
#define UNIT_NS     100000
#define PERIOD_MIN  15
#define PERIOD_MAX  57                  /* tilt при этом 9.98 мс — у предела драйвера */

static int fd[PTZ_AXES] = { -1, -1 };
static int limit[PTZ_AXES];
static int period_ns[PTZ_AXES];
static int fresh;                       /* выводы до нас не назначались: положение ядру неизвестно */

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

/* Назначены ли выводы: чтение устройства отдаёт «gpio×4,enable,reverse,период,шаги», до назначения — нули. */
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
    int e;

    if (period != c->period)
        msg("период шага %d вне %d..%d, взят %d", c->period, PERIOD_MIN, PERIOD_MAX, period);
    period_ns[PTZ_PAN] = period * UNIT_NS;
    period_ns[PTZ_TILT] = period * UNIT_NS / 4 * 7;
    limit[PTZ_PAN] = c->pan_steps;
    limit[PTZ_TILT] = c->tilt_steps;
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
        /* Прежний vrec мог умереть на ходу, тогда мотор ещё едет. */
        if (ioctl(fd[a], MOTOR_SET_MAX_STEP, &limit[a]) || hal_ptz_stop(a)) {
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
    return drv(axis, 1, inverted[axis] ? -steps : steps);
}

int hal_ptz_stop(int axis)
{
    if (drv(axis, 0, 0))
        return -1;
    usleep(period_ns[axis] / 1000 * 2);     /* последний такт таймера: он и обесточивает обмотки */
    return 0;
}

int hal_ptz_moving(int axis)
{
    int v;

    return ioctl(fd[axis], MOTOR_GET_IS_MOVING, &v) ? -1 : !!v;
}

int hal_ptz_pos(int axis, int *pos)
{
    int v;

    if (ioctl(fd[axis], MOTOR_GET_CURRENT_POS, &v))
        return -1;
    *pos = inverted[axis] ? limit[axis] - v : v;
    return 0;
}

int hal_ptz_set_pos(int axis, int pos)
{
    int v = inverted[axis] ? limit[axis] - pos : pos;   /* в хоминге бывает < 0: вверх драйвер это считает верно */

    return ioctl(fd[axis], MOTOR_SET_CURRENT_POS, &v) ? -1 : 0;
}

int hal_ptz_needs_homing(void)
{
    return fresh;
}
