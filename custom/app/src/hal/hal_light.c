/*
 * hal_light.c — подсветка ST426-8M: ЗАГЛУШКИ (FEAT_LIGHT=0, не собирается).
 *
 * Что известно: ipcam умеет ИК и ночной режим (в appfs/sensor/ лежат профили
 * *_night_* и *_whitelight_*), значит и светодиоды, и механика IR-cut на плате есть.
 * Чего не хватает: номеров GPIO. Известны только 13 (сброс сенсора) и 47 (сброс Wi-Fi) —
 * их трогать нельзя. Снимать номера подсветки из ipcam (поиск рядом с загрузкой
 * профилей *_night_*) либо тыком по /sys/class/gpio на живой камере.
 *
 * Включать FEAT_LIGHT=1 в board.mk только после того, как номера сняты: ошибка здесь
 * дёргает чужой вывод.
 */
#include <stddef.h>

#include "hal/hal_light.h"

int hal_light_init(void) { return -1; }
void hal_light_deinit(void) {}

int hal_ircut_set(int mode) { (void)mode; return -1; }
int hal_ir_led(int on) { (void)on; return -1; }
int hal_white_led(int percent) { (void)percent; return -1; }
int hal_light_sensor(int *value) { (void)value; return -1; }
