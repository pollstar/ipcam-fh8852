/*
 * isp_core.h — свой ISP поверх /dev/mem, минуя libisp/libispcore.
 * Разбор схемы и происхождение чисел — в шапке isp_core.c.
 */
#ifndef ISP_CORE_H
#define ISP_CORE_H

#include <stdint.h>

/* Отобразить блок регистров ISP (0xe8400000, 0x3240). Повторный вызов — не ошибка. */
int isp_core_open(void);
void isp_core_close(void);

/* Залить стоковые таблицы регистров и задать геометрию. Отображает сам. */
int isp_core_init(uint32_t width, uint32_t height);

/* Не применять регистры, найденные сверкой срезов (--no-extra-regs).
 * Нужен, чтобы отличить их действие от прочих изменений. */
void isp_core_no_extra(int on);

/* Не применять гамма-кривую (--no-gamma). У живого стока блок
 * 0x690..0x890 нулевой, хотя таблица и взята из его Ispp_Init. */
void isp_core_no_gamma(int on);
void isp_core_no_curve3(int on);

/* Чёрно-белый режим (--mono) и тональная компрессия (--drc). По умолчанию
 * цвет включён, DRC выключен. DRC задавать до isp_core_start, ч/б можно и на ходу. */
void isp_core_mono(int on);

/* Отражение кадра сенсором (бит 0 flip, бит 1 mirror): задаёт байеровский шаблон.
 * До isp_core_start(); сам сенсор отражает cv2003_flipmirror(). */
void isp_core_flipmirror(unsigned bits);
/* То же на работающем ISP: шаблон сразу пишется в регистр. Звать из потока, который ведёт AE и AWB. */
void isp_core_flipmirror_live(unsigned bits);

/* 1 — кадр повёрнут на 180°, шаблон начинается с синего: статистика и усиления
 * баланса разложены по положению в шаблоне, и красный с синим там переставлены. */
int isp_core_blue_first(void);
void isp_core_drc(int on);

/* Раздельные усиления цветности U и V в матрице RGB -> YUV, 64 = 1.0. */
void isp_core_chroma_gain(unsigned u, unsigned v);

/* Шумоподавление под текущее усиление (U.6, 64 = 1.0x). Звать после isp_core_start и после каждого шага AE. */
void isp_core_nr_by_gain(unsigned gain);

void isp_core_no_ispp(int on);
void isp_core_no_ispf(int on);
void isp_core_skip_range(uint32_t lo, uint32_t hi);

/* Только геометрия: вход, выход и обрезка. Требует уже отображённых регистров. */
int isp_set_geometry(uint32_t width, uint32_t height);

/* Пустить конвейер — стоковый Isp_PkgEnable. */
/* Полярности синхросигналов VI от сенсора (стоковый sensorDp_setAttribute2Isp).
 * get_attr — хук get_sensor_attribute драйвера сенсора; NULL допустим.
 * Для cv2003 шаг пустой: тот на "VI_POL" отвечает -1. */
int isp_set_vi_pol(int (*get_attr)(char *name, uint32_t *value));

int isp_core_start(void);

/* Доступ к одному регистру: для пробников и отладки.
 * read возвращает 0, если регистры не отображены или смещение за пределами. */
uint32_t isp_core_read(uint32_t off);
int isp_core_write(uint32_t off, uint32_t val);

#endif /* ISP_CORE_H */

/* Выделить пул "isp" через libvmm и передать драйверу буфер кадров и
 * статистики (ioctl 0x40016920). Без этого первое прерывание ISP роняет
 * ядро в ispf_get_stat. ispfd — открытый /dev/isp. */
int isp_core_alloc_bufs(int ispfd, unsigned frames);

/* Один оборот рабочего цикла ISP: забрать статистику (0x80786905) и
 * отпустить её (0x40016911). Команда статистики — единственное место,
 * откуда драйвер зовёт triBuf_switch_out, то есть без неё тройные
 * кольца буферов не проворачиваются и конвейер встаёт. Сток крутит это
 * из своего потока через API_ISP_Run. */
int isp_core_run_once(int ispfd);
