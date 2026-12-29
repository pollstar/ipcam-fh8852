/*
 * ptzprobe.c — test of hal_ptz.c on a live camera. Built together with hal_ptz.c itself; vrec must run with ptz=0.
 *
 *   custom/tools/build.sh ptzprobe
 *   ssh st426 'cat > /tmp/ptzprobe && chmod +x /tmp/ptzprobe' < custom/app/out/build/ptzprobe
 *   ptzprobe pan|tilt <steps> [period]    signed move; period is in hal_ptz.c units (0.1 ms), default 20
 *
 * The counter is set to the middle of the margin before a move, so travel limits do not interfere: watch for the end stop yourself.
 * Ctrl-C stops the motor.
 */
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/log.h"
#include "hal/hal_ptz.h"

#define SPAN 20000

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

void vmsg(const char *tag, const char *fmt, va_list ap)
{
    fprintf(stderr, "[%s] ", tag);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

int main(int argc, char **argv)
{
    struct hal_ptz_cfg c = { SPAN, SPAN, argc > 3 ? atoi(argv[3]) : 20 };
    struct timespec a, b;
    int axis, steps, pos = 0, m = 0;

    if (argc < 3 || !(steps = atoi(argv[2])) || abs(steps) > SPAN / 2) {
        fprintf(stderr, "ptzprobe pan|tilt <шаги> [период]\n");
        return 2;
    }
    axis = strcmp(argv[1], "tilt") ? PTZ_PAN : PTZ_TILT;
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    if (hal_ptz_init(&c))
        return 1;
    printf("needs_homing %d\n", hal_ptz_needs_homing());
    hal_ptz_set_pos(axis, SPAN / 2);
    clock_gettime(CLOCK_MONOTONIC, &a);
    if (hal_ptz_move(axis, steps)) {
        perror("move");
        hal_ptz_deinit();
        return 1;
    }
    while (!stop && (m = hal_ptz_moving(axis)) == 1)
        usleep(5000);
    hal_ptz_stop(axis);
    clock_gettime(CLOCK_MONOTONIC, &b);
    hal_ptz_pos(axis, &pos);
    printf("пройдено %d из %d за %.2f с%s\n", pos - SPAN / 2, steps,
           b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9, m < 0 ? ", ошибка опроса" : "");
    hal_ptz_deinit();
    return m < 0;
}
