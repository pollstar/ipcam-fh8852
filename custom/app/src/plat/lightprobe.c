/*
 * lightprobe.c — checking hal_light.c on a live camera, without vrec. Built together with hal_light.c itself.
 *
 *   custom/tools/build.sh lightprobe
 *   scp custom/app/out/build/lightprobe st426:/tmp/
 *   lightprobe sensor [s]     the sensor once every 0.5 s (cover it with a hand — it should drop below 1200)
 *   lightprobe night | day    IR-cut pulse
 *   lightprobe ir S           IR for S seconds
 *   lightprobe white % S      white for S seconds
 *
 * The lamps go out on exit and on Ctrl-C.
 */
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/log.h"
#include "hal/hal_light.h"

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

void vmsg(const char *tag, const char *fmt, va_list ap)
{
    fprintf(stderr, "[%s] ", tag);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

static void wait_show(double sec)
{
    int v;

    for (int i = 0; i < sec * 2 && !stop; i++) {
        printf("sensor %d\n", hal_light_sensor(&v) ? -1 : v);
        fflush(stdout);
        usleep(500000);
    }
}

int main(int argc, char **argv)
{
    const char *c = argc > 1 ? argv[1] : "";
    int rc = 0;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGHUP, on_sig);
    if (hal_light_init())
        return 1;
    if (!strcmp(c, "sensor")) {
        wait_show(argc > 2 ? atof(argv[2]) : 1);
    } else if (!strcmp(c, "night") || !strcmp(c, "day")) {
        rc = hal_ircut_set(*c == 'n' ? HAL_IR_ON : HAL_IR_OFF);
    } else if (!strcmp(c, "ir") && argc > 2) {
        rc = hal_ir_led(1);
        wait_show(atof(argv[2]));
        rc |= hal_ir_led(0);
    } else if (!strcmp(c, "white") && argc > 3) {
        rc = hal_white_led(atoi(argv[2]));
        wait_show(atof(argv[3]));
        rc |= hal_white_led(0);
    } else {
        fprintf(stderr, "lightprobe sensor [s] | night | day | ir s | white %% s\n");
        rc = 2;
    }
    hal_light_deinit();
    printf("%s: %s\n", c, rc ? "ERROR" : "ok");
    return rc ? 1 : 0;
}
