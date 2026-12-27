/* Открытие потребителей кадра: media_process, кодер, JPEG, BGM.
 *
 * ЗАЧЕМ. Трасса работающего стока (822 кадра, ноль переполнений) против
 * нашей (6 кадров, сброс каждые 40 мс) показала ровно одно существенное
 * различие: сток перед пуском открывает четыре устройства, которых мы
 * не открывали вовсе.
 *
 *   [MEDIA] fh_media_open   media_process open success
 *   [VPU]   vpu_hook_drv_open
 *   [VENC]  hhe_open        hhe open success!
 *   [JPEG]  jpeg_open       jpeg open success
 *   [BGM]   bgm_open        bgm open success
 *
 * Это смыкается с разбором vpu_check_idle (isp.ko 0x160c4): она
 * сводится к media_object_is_buf_used (media_process.ko 0x76fc),
 * которая обходит СПИСОК ПОТРЕБИТЕЛЕЙ буфера и у каждого спрашивает
 * «занят ли». Если потребителей нет вовсе, забирать кадр некому —
 * буфер не освобождается, и конвейер срывается в переполнение.
 *
 * Тот же набор устройств независимо подтверждён разбором стокового
 * FH_SYS_Init год назад (см. isp_ioctl_shim.c): «После FH_SYS_Init
 * открыты только media_process, enc, jpeg и bgm».
 *
 * ПРО ПОРЯДОК. В памяти проекта записано жёсткое правило: открывать
 * /dev/media_process ТОЛЬКО после настройки кодера, иначе GET_SYS_SIZE
 * роняет ядро. Трасса стока открывает его первым — и противоречия тут
 * нет. Обе функции-обработчика (fh_media_open 0x3888 в
 * media_process.ko и hhe_open 0x156c4 в enc.ko) устроены одинаково:
 * ведут счётчик ссылок и реально открывают драйвер лишь при переходе
 * счётчика в 1. То есть в трассе виден сам open(), а правило — про
 * момент ioctl-НАСТРОЙКИ кодера (GET_SYS_SIZE, SET_SYS_ADDR), которая
 * в трассу не попадает. Здесь мы только открываем, кодер не настраиваем,
 * поэтому правило не нарушается.
 *
 * ВАЖНО: если когда-нибудь к этому модулю добавится настройка кодера,
 * порядок придётся пересмотреть — см. память st426-venc-device-order.
 */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

#include "media_consumers.h"

/* Порядок ровно как в трассе стока. media_process первым: он держит
 * список потребителей, к которому прицепляются остальные. */
static const char *const dev_names[MEDIA_CONS_COUNT] = {
	"/dev/media_process",
	"/dev/enc",
	"/dev/jpeg",
	"/dev/bgm",
};

/* /dev/media_process обязан закрыться ПОСЛЕДНИМ, после /dev/isp.
 *
 * Его последнее закрытие освобождает таблицу объектов целиком (media_object_exit), а драйвер VPU держит на неё
 * указатели до своего закрытия и на каждом кадре, прямо в прерывании, зовёт по ним функцию
 * (vpu_check_idle -> media_object_is_buf_used). Если память успели занять — паника. Проверено на камере
 * 2026-12-27: ядро падало между закрытием media_process и закрытием /dev/isp.
 *
 * При аварийном завершении (kill -9, нехватка памяти) файлы закрывает ядро, по возрастанию номеров, а открывается
 * media_process первым. Поэтому номер у него заведомо больше остальных. */
#define MEDIA_FD_MIN 250

static int fds[MEDIA_CONS_COUNT] = { -1, -1, -1, -1 };

/* Открывает один /dev/media_process. Звать ДО первого открытия /dev/isp.
 *
 * Первое открытие media_process зовёт media_object_init, а та обнуляет таблицу
 * объектов целиком. Объект VPU (номер 2) создаёт первое открытие /dev/isp, и
 * если media_process открыть после него, каналы VPSS из таблицы пропадают:
 * кадры идут, а привязка к кодеру отвечает 0x81014102. */
int media_process_open(void)
{
	if (fds[MEDIA_CONS_MEDIA] < 0) {
		int fd = open(dev_names[MEDIA_CONS_MEDIA], O_RDWR);
		int high = fd < 0 ? -1 : fcntl(fd, F_DUPFD, MEDIA_FD_MIN);

		if (high >= 0) {
			close(fd);
			fd = high;
		}
		fds[MEDIA_CONS_MEDIA] = fd;
	}
	if (fds[MEDIA_CONS_MEDIA] < 0)
		fprintf(stderr, "%s: %s\n", dev_names[MEDIA_CONS_MEDIA],
			strerror(errno));
	return fds[MEDIA_CONS_MEDIA] < 0 ? -1 : 0;
}

/* Открывает всех потребителей кадра.
 *
 * Возвращает число успешно открытых. Неудача на отдельном устройстве
 * НЕ считается ошибкой: не все четыре обязательны для прохождения
 * кадра, а какое именно окажется нужным — как раз и выясняем. Поэтому
 * открываем что получится и сообщаем по каждому. */
int media_consumers_open(void)
{
	int opened = 0;
	int i;

	puts("\n-- потребители кадра --");
	media_process_open();
	for (i = 0; i < MEDIA_CONS_COUNT; i++) {
		if (fds[i] >= 0)
			continue;	/* уже открыт */

		fds[i] = open(dev_names[i], O_RDWR);
		if (fds[i] < 0) {
			printf("  %-20s не открылся: %s\n",
			       dev_names[i], strerror(errno));
			continue;
		}
		printf("  %-20s открыт, fd=%d\n", dev_names[i], fds[i]);
		opened++;
	}
	return opened;
}

/* Закрывает всех потребителей, media_process последним. Звать после закрытия /dev/isp. Безопасно звать повторно. */
void media_consumers_close(void)
{
	int i;

	for (i = MEDIA_CONS_COUNT - 1; i >= 0; i--) {
		if (fds[i] >= 0) {
			close(fds[i]);
			fds[i] = -1;
		}
	}
}

/* Дескриптор отдельного устройства: -1, если не открыто. */
int media_consumers_fd(enum media_consumer which)
{
	if (which < 0 || which >= MEDIA_CONS_COUNT)
		return -1;
	return fds[which];
}
