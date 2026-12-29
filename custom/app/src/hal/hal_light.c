/*
 * hal_light.c — light of ST426-8M: mechanical IR-cut, IR illumination, white light, light sensor.
 *
 * Pins and sequences are taken from the stock ipcam (doc/stock-architecture.md, 3.7) and verified on the camera
 * 2026-12-26:
 *   IR-cut     GPIO 4 (day) and GPIO 40 (night): a 100 ms pulse on one of them, both at 0 at rest;
 *   IR         PWM0 (GPIO 43 pad), white — PWM1 (GPIO 44), period 10 us, direct polarity;
 *   PWM11      (GPIO 29) repeats the brightness of the lit lamp. Whether the lamps work without it is not verified: we do as stock does;
 *   sensor     /dev/fh_sadc, channel 1, millivolts: higher means lighter, in the light it tops out at 1800.
 *
 * The numbers are valid only for product=WS03T: other models of the same vendor have other things on these pins.
 *
 * Modes and day/night are handled by the common light.c. The black-and-white profile is not enabled here either: it is in the ISP
 * (hal_isp_load_cfg). Without it a night frame with IR is magenta.
 */
#define LOG_TAG "light"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "core/log.h"
#include "hal/hal_light.h"

#define PINCTRL "/proc/driver/pinctrl"
#define PWM     "/proc/driver/pwm"
#define SADC    "/dev/fh_sadc"
#define GPIO    "/sys/class/gpio"       /* the directories are named GPIO<N>, not gpio<N> */

#define IRCUT_DAY   4
#define IRCUT_NIGHT 40
#define IRCUT_MS    100                 /* as in stock; must not be held longer: the coil heats up */

enum { CH_IR, CH_WHITE, CH_COMMON, CH_N };
static const int pwm_id[CH_N] = { 0, 1, 11 };
#define PWM_MASK   ((1u << 0) | (1u << 1) | (1u << 11))
#define PERIOD_NS  10000
#define DUTY_MAX   8500                 /* 100 % for the caller is the stock ceiling, max_led_brightness=85 */

#define SADC_READ  1                    /* command number without _IO: that is how the driver has it */
#define SADC_CH    1
#define SADC_SAT   1790                 /* in the light the sensor sits at 1800 */

static struct {
    pthread_mutex_t mtx;
    int ready;
    int sadc;
    int duty[CH_N];                     /* on the hardware, ns; -1 — unknown */
} L = { .mtx = PTHREAD_MUTEX_INITIALIZER, .sadc = -1, .duty = { -1, -1, -1 } };

static void llog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void llog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vmsg(LOG_TAG, fmt, ap);
    va_end(ap);
}

/* One whole record. -1 — failed, the reason is already in the log. */
static int put(const char *path, const char *val)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC), e = 0;
    ssize_t n;

    if (fd < 0) {
        llog("%s: %s", path, strerror(errno));
        return -1;
    }
    n = write(fd, val, strlen(val));
    if (n != (ssize_t)strlen(val))
        e = n < 0 ? errno : EIO;
    close(fd);
    if (e)
        llog("%s: '%s': %s", path, val, strerror(e));
    return e ? -1 : 0;
}

static int mux(const char *func, int n, int sel)
{
    char s[48];

    snprintf(s, sizeof(s), "mux, %s%d, %s%d, %d", func, n, func, n, sel);
    return put(PINCTRL, s);
}

/* ---------- IR-cut ---------- */

static int gpio_set(int n, int val)
{
    char path[48];

    snprintf(path, sizeof(path), GPIO "/GPIO%d/value", n);
    return put(path, val ? "1" : "0");
}

/* Make the pin an output at zero. "low" sets direction and level at once, without a spike on the coil. */
static int gpio_init(int n)
{
    char path[48], num[8];

    snprintf(path, sizeof(path), GPIO "/GPIO%d/direction", n);
    if (access(path, F_OK)) {
        snprintf(num, sizeof(num), "%d", n);
        if (put(GPIO "/export", num))
            return -1;
    }
    return mux("GPIO", n, 0) || put(path, "low") ? -1 : 0;
}

/* A full pause: a signal (SIGUSR2 is an ordinary vrec command) must not shorten the pulse, the filter would get stuck halfway. */
static void pause_ms(int ms)
{
    struct timespec t = { .tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000L };

    while (nanosleep(&t, &t) && errno == EINTR)
        ;
}

/* De-energise both coils. Tries both, even if the first one failed. */
static int ircut_idle(void)
{
    int a = gpio_set(IRCUT_DAY, 0), b = gpio_set(IRCUT_NIGHT, 0);

    return a || b ? -1 : 0;
}

int hal_ircut_set(int mode)
{
    int rc = -1;

    pthread_mutex_lock(&L.mtx);
    if (L.ready && !ircut_idle()) {     /* the opposite one to zero before the pulse: only one may be energised */
        rc = gpio_set(mode == HAL_IR_ON ? IRCUT_NIGHT : IRCUT_DAY, 1);
        if (!rc)
            pause_ms(IRCUT_MS);
        if (ircut_idle())
            rc = -1;
    }
    pthread_mutex_unlock(&L.mtx);
    return rc;
}

/* ---------- lamps ---------- */

static int pwm_set(int ch, int duty)
{
    char s[64];

    if (L.duty[ch] == duty)
        return 0;
    /* id, mask of enabled channels, duty, period, number of pulses (0 — endless), delay, phase, stop level */
    snprintf(s, sizeof(s), "%d,%u,%d,%d,0,0,0,0", pwm_id[ch], PWM_MASK, duty, PERIOD_NS);
    if (put(PWM, s)) {
        L.duty[ch] = -1;
        return -1;
    }
    L.duty[ch] = duty;
    return 0;
}

static int lamp_set(int ch, int percent)
{
    int other = ch == CH_IR ? CH_WHITE : CH_IR, duty, a, b;

    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    duty = DUTY_MAX * percent / 100;
    a = pwm_set(ch, duty);
    b = pwm_set(CH_COMMON, duty > L.duty[other] ? duty : L.duty[other]);
    return a || b ? -1 : 0;
}

static int lamp(int ch, int percent)
{
    int rc = -1;

    pthread_mutex_lock(&L.mtx);
    if (L.ready)
        rc = lamp_set(ch, percent);
    pthread_mutex_unlock(&L.mtx);
    return rc;
}

int hal_ir_led(int on) { return lamp(CH_IR, on ? 100 : 0); }
int hal_white_led(int percent) { return lamp(CH_WHITE, percent); }

static int lamps_off(void)
{
    int rc = 0;

    for (int i = 0; i < CH_N; i++) {
        L.duty[i] = -1;                 /* write in any case: the hardware may still hold what is left from the previous run */
        if (pwm_set(i, 0))
            rc = -1;
    }
    return rc;
}

/* ---------- sensor ---------- */

int hal_light_sensor(int *value)
{
    struct { unsigned ch; int mv; } a = { .ch = SADC_CH, .mv = -1 };
    int rc = -1;

    pthread_mutex_lock(&L.mtx);
    if (L.sadc >= 0 && ioctl(L.sadc, SADC_READ, &a) >= 0 && a.mv >= 0) {
        if (value)
            *value = a.mv;
        rc = 0;
    }
    pthread_mutex_unlock(&L.mtx);
    return rc;
}

int hal_light_sensor_sat(void) { return SADC_SAT; }

/* ---------- lifecycle ---------- */

/* The sensor is optional: without it the light is controlled manually. We do not move the filter — light.c will set the position. */
int hal_light_init(void)
{
    int rc = 0;

    pthread_mutex_lock(&L.mtx);
    if (!L.ready) {
        /* Zero brightness before switching the pads, otherwise the lamp blinks. */
        if (gpio_init(IRCUT_DAY) || gpio_init(IRCUT_NIGHT) || lamps_off() ||
            mux("PWM", 0, 0) || mux("PWM", 1, 0) || mux("PWM", 11, 1)) {
            llog("not available");
            lamps_off();
            rc = -1;
        } else {
            L.ready = 1;
            if (!mux("SADC_XAIN", 1, 0))
                L.sadc = open(SADC, O_RDWR | O_CLOEXEC);
            if (L.sadc < 0)
                llog("no light sensor (" SADC ")");
        }
    }
    pthread_mutex_unlock(&L.mtx);
    return rc;
}

void hal_light_deinit(void)
{
    pthread_mutex_lock(&L.mtx);
    if (L.ready) {
        lamps_off();
        ircut_idle();
        L.ready = 0;
    }
    if (L.sadc >= 0)
        close(L.sadc);
    L.sadc = -1;
    pthread_mutex_unlock(&L.mtx);
}
