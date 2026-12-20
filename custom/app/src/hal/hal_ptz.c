/*
 * hal_ptz.c — моторы поворотной платформы ST426-8M через motor.ko.
 *
 * Драйвер (GPL, author wangyx@fullhan.com, vermagic 4.9.129) заводит два символьных устройства:
 * /dev/motor-0 — pan, /dev/motor-1 — tilt (так их зовёт и стоковый ipcam).
 *
 * У драйвера два интерфейса, и мы берём ТЕКСТОВЫЙ, а не ioctl: он самодокументирован строками
 * внутри .ko, тогда как номера ioctl'ов пришлось бы реверсить из ipcam. Из motor.ko:
 *
 *   "eg. echo '22,26,27,28,4' > /dev/motor-%d"      — назначить GPIO
 *   "cmd, enable, reverse, num of step(pulse), time of pulse(ns)"
 *   "eg. echo '0,1,1,100,1000000' > /dev/motor-%d"  — команда хода
 *
 * То есть ход задаётся пятью числами:
 *   cmd      0 — ход (других в сообщении об ошибке не перечислено)
 *   enable   1 — включить обмотки
 *   reverse  направление, 0/1
 *   steps    сколько шагов (импульсов), >= 0 ("step_num shouldn't be less than 0")
 *   period   длительность импульса, нс ("set pulse width is out of range" — есть предел)
 *
 * GPIO: пять чисел на канал. Стоковый порядок с платы ещё НЕ СНЯТ — insmod в load_driver.sh
 * идёт без параметров, а назначение делает ipcam своим MOTOR_SET_GPIO. Поэтому номера берутся
 * из motor.conf (см. ptz_load_gpio); без файла модуль честно отказывается работать, а не
 * двигает что попало: "please set motor gpio firstly".
 *
 * Счётчик шагов драйвер ведёт сам (ipcam зовёт MOTOR_GET_CURRENT_POS), но через текстовый
 * интерфейс его не прочитать, поэтому положение здесь считает этот файл, а hal_ptz_pos
 * отдаёт его общему коду. Концевиков нет → hal_ptz_needs_homing() == 1, хоминг делает
 * общий src/core/ptz.c ходом в упор.
 *
 * Ход синхронный: write возвращается, когда драйвер отсчитал импульсы (он держит hrtimer,
 * см. motor0_drive_func). Поэтому hal_ptz_moving() отвечает по собственному флагу, который
 * снимается после write; общий код этим и пользуется.
 */
#define LOG_TAG "ptz"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/log.h"
#include "hal/hal_ptz.h"

#define MOTOR_DEV "/dev/motor-%d"
#define MOTOR_CONF "/mnt/sdcard/custom/app/motor.conf"

/* Предел длительности импульса драйвера неизвестен ("out of range" есть, границы нет).
 * Эти рамки — от механики шаговика: быстрее 1 мс на шаг он срывается, медленнее 50 мс
 * ехать незачем. Уточнить на живой камере. */
#define PULSE_MIN_NS   1000000L         /* 1 мс */
#define PULSE_MAX_NS  50000000L         /* 50 мс */

static struct {
    int fd[PTZ_AXES];
    int limit[PTZ_AXES];
    int pos[PTZ_AXES];                  /* шагов от упора; счётчик наш, драйвер его не отдаёт */
    int known[PTZ_AXES];                /* положение достоверно (прошёл хоминг) */
    int moving;
    long period_ns;
    int reverse[PTZ_AXES];
    pthread_mutex_t mtx;
} m = { .fd = { -1, -1 }, .mtx = PTHREAD_MUTEX_INITIALIZER };

static void msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

/*
 * Назначение GPIO. Строка в motor.conf — ровно то, что ждёт драйвер, по строке на канал:
 *
 *   motor0=22,26,27,28,4
 *   motor1=...
 *
 * Пять чисел: четыре вывода обмоток и, судя по примеру, пятое — что-то общее (ток/enable).
 * Разбирать их здесь незачем: строка уходит в драйвер как есть.
 */
static int ptz_load_gpio(int axis, char *out, size_t len)
{
    char line[128], key[16];
    FILE *f = fopen(MOTOR_CONF, "r");
    int found = 0;

    if (!f)
        return -1;
    snprintf(key, sizeof(key), "motor%d=", axis);
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '#' || strncmp(p, key, strlen(key)))
            continue;
        p += strlen(key);
        p[strcspn(p, "\r\n")] = 0;
        snprintf(out, len, "%s", p);
        found = 1;
        break;
    }
    fclose(f);
    return found ? 0 : -1;
}

int hal_ptz_init(const struct hal_ptz_cfg *c)
{
    char path[32], gpio[128];

    if (!c)
        return -1;
    m.limit[PTZ_PAN] = c->pan_steps;
    m.limit[PTZ_TILT] = c->tilt_steps;
    m.reverse[PTZ_PAN] = c->pan_reverse ? 1 : 0;
    m.reverse[PTZ_TILT] = 0;

    m.period_ns = (long)c->period * 1000;       /* период в мкс из настроек → нс */
    if (m.period_ns < PULSE_MIN_NS || m.period_ns > PULSE_MAX_NS) {
        long was = m.period_ns;
        m.period_ns = m.period_ns < PULSE_MIN_NS ? PULSE_MIN_NS : PULSE_MAX_NS;
        msg("период шага %ld нс вне %ld..%ld, взят %ld", was, PULSE_MIN_NS, PULSE_MAX_NS, m.period_ns);
    }

    for (int a = 0; a < PTZ_AXES; a++) {
        if (!m.limit[a])                        /* оси нет на плате */
            continue;
        snprintf(path, sizeof(path), MOTOR_DEV, a);
        m.fd[a] = open(path, O_RDWR);
        if (m.fd[a] < 0) {
            msg("%s: %s (загружен ли motor.ko?)", path, strerror(errno));
            hal_ptz_deinit();
            return -1;
        }
        /* Без назначения GPIO драйвер откажет: "please set motor gpio firstly". */
        if (ptz_load_gpio(a, gpio, sizeof(gpio))) {
            msg("нет motor%d= в %s: номера GPIO моторов со стоковой платы не сняты, "
                "назначить их должен этот файл", a, MOTOR_CONF);
            hal_ptz_deinit();
            return -1;
        }
        if (write(m.fd[a], gpio, strlen(gpio)) < 0) {
            msg("%s: назначение GPIO «%s»: %s", path, gpio, strerror(errno));
            hal_ptz_deinit();
            return -1;
        }
        m.pos[a] = 0;
        m.known[a] = 0;
    }
    return 0;
}

void hal_ptz_deinit(void)
{
    hal_ptz_stop(-1);
    for (int a = 0; a < PTZ_AXES; a++)
        if (m.fd[a] >= 0) {
            close(m.fd[a]);
            m.fd[a] = -1;
        }
}

int hal_ptz_limit(int axis)
{
    return axis >= 0 && axis < PTZ_AXES ? m.limit[axis] : 0;
}

/* Один ход: cmd, enable, reverse, steps, period_ns. Возвращается после отсчёта импульсов. */
static int motor_run(int axis, int steps, int reverse)
{
    char cmd[64];
    int n;

    if (m.fd[axis] < 0 || steps <= 0)
        return -1;
    n = snprintf(cmd, sizeof(cmd), "0,1,%d,%d,%ld", reverse, steps, m.period_ns);
    if (write(m.fd[axis], cmd, n) < 0) {
        msg("motor-%d: ход «%s»: %s", axis, cmd, strerror(errno));
        return -1;
    }
    return 0;
}

int hal_ptz_move(int axis, int steps)
{
    int reverse, ret;

    if (axis < 0 || axis >= PTZ_AXES || !steps)
        return -1;
    pthread_mutex_lock(&m.mtx);
    reverse = (steps < 0) ^ m.reverse[axis];
    m.moving |= 1 << axis;
    ret = motor_run(axis, steps < 0 ? -steps : steps, reverse);
    if (!ret)
        m.pos[axis] += steps;           /* драйвер отсчитал всё, что просили */
    m.moving &= ~(1 << axis);
    pthread_mutex_unlock(&m.mtx);
    return ret;
}

int hal_ptz_goto(int axis, int pos)
{
    int d;

    if (axis < 0 || axis >= PTZ_AXES)
        return -1;
    pthread_mutex_lock(&m.mtx);
    d = pos - m.pos[axis];
    pthread_mutex_unlock(&m.mtx);
    return d ? hal_ptz_move(axis, d) : 0;
}

int hal_ptz_stop(int axis)
{
    /* Ход синхронный: к возврату write мотор уже стоит, останавливать нечего.
     * Обмотки обесточиваем нулевым ходом с enable=0 — на случай, если драйвер
     * оставляет их под током (проверить на камере). */
    char cmd[] = "0,0,0,0,0";

    for (int a = 0; a < PTZ_AXES; a++) {
        if (axis >= 0 && a != axis)
            continue;
        if (m.fd[a] >= 0 && write(m.fd[a], cmd, sizeof(cmd) - 1) < 0)
            return -1;
    }
    return 0;
}

int hal_ptz_moving(int axis)
{
    int v;

    pthread_mutex_lock(&m.mtx);
    v = axis < 0 ? !!m.moving : !!(m.moving & (1 << axis));
    pthread_mutex_unlock(&m.mtx);
    return v;
}

int hal_ptz_pos(int axis, int *pos)
{
    int ret = -1;

    if (axis < 0 || axis >= PTZ_AXES || !pos)
        return -1;
    pthread_mutex_lock(&m.mtx);
    if (m.known[axis]) {
        *pos = m.pos[axis];
        ret = 0;
    }
    pthread_mutex_unlock(&m.mtx);
    return ret;
}

int hal_ptz_set_pos(int axis, int pos)
{
    if (axis < 0 || axis >= PTZ_AXES)
        return -1;
    pthread_mutex_lock(&m.mtx);
    m.pos[axis] = pos;
    m.known[axis] = 1;
    pthread_mutex_unlock(&m.mtx);
    return 0;
}

int hal_ptz_needs_homing(void)
{
    return 1;                           /* концевиков нет; через текстовый интерфейс
                                           счётчик драйвера не прочитать */
}
