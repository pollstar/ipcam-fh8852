/*
 * isp_sensor.h — подъём сенсора для своего ISP, в обход libisp.
 * Что делает каждый шаг и откуда взят порядок — в шапке isp_sensor.c.
 */
#ifndef ISP_SENSOR_H
#define ISP_SENSOR_H

#include <stdint.h>

/* Создать драйвер, проверить связь, прочитать разрешение, init + сброс + формат.
 * Разрешение отдаётся наружу: ISP настраивается по нему, а не по зашитым числам. */
int isp_sensor_up(uint32_t *width, uint32_t *height);

/* Вооружить VI и статистику: ioctl 0x6919 к /dev/isp. Звать ПОСЛЕ настройки
 * регистров и ДО пуска конвейера — так стоит в стоковом isp_core_resume. */
/* Хук get_sensor_attribute поднятого сенсора, или NULL. Нужен isp_set_vi_pol. */
int (*isp_sensor_attr_hook(void))(char *name, uint32_t *value);

/* Настройка приёмника MIPI (стоковый mipi_init). lanes — число линий MIPI,
 * mode_param — второй байт записи таблицы режимов; оба сток берёт из таблицы
 * своего драйвера сенсора. Открывает и закрывает свой дескриптор /dev/isp. */
int isp_mipi_init(unsigned lanes, unsigned rate_code, int wdr);

/* Запуск ISP в драйвере (ioctl 0x690a -> isp_start). Стоковый isp_core_init
 * шлёт его первым, до отображения регистров. */
int isp_core_driver_start(int ispfd);

int isp_sensor_arm(int ispfd);

/* Пустить поток с сенсора. Последний шаг, уже после пуска конвейера ISP. */
int isp_sensor_kick(void);

void isp_sensor_down(void);

/* Задать выдержку в строках (--exposure). Автоэкспозиции нет, после
 * инициализации выдержка равна почти всему кадру — при свете это
 * пересвет. Меньшее значение = более короткая экспозиция. */
int cv2003_exposure_lines(unsigned lines);
int cv2003_gain_u6(unsigned gain);

/* Зеркало и переворот: бит 0 flip, бит 1 mirror. Вместе с isp_core_flipmirror(). */
int cv2003_flipmirror(unsigned bits);

/* Остановить поток сенсора, ничего больше не трогая. Для сторожа (video_guard.c). */
int cv2003_stream_off(void);

/* Из cv2003_sensor.c. */
struct isp_sensor_if;
extern struct isp_sensor_if *Sensor_Create(void);

#endif /* ISP_SENSOR_H */
