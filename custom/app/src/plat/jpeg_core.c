/* Снимки JPEG: канал на /dev/jpeg, привязка и поток на /dev/media_process.
 *
 * Номера и раскладки сверены по jpeg_ioctrl (jpeg.ko) и стоковым _JPEG_* / p_snapshot_get_data (ipcam).
 *
 * КАК УСТРОЕН СНИМОК. Канал JPEG регистрируется приёмником с пределом «один кадр» (jpeg_set_chn_cfg,
 * второе слово media_object_register), и media_object_send после первого принятого кадра его обходит. Поэтому
 * одна привязка к каналу VPSS — ровно один снимок, а новая привязка обнуляет счёт. Кодер H.264 на том же канале
 * VPSS стоит в том же списке приёмников и ничего не замечает.
 *
 * Готовый снимок драйвер держит до RELEASE: пока он не возвращён, следующие кадры отбрасываются.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>

#include "jpeg_core.h"

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

/* Команды /dev/jpeg. Первое слово у всех, кроме SET_CFG, — тип канала: 1 снимки, 2 MJPEG. */
#define JPG_CREATE_CHN  0xc0184a00u	/* 24 б: {тип, phys, virt, size, w, h}    */
#define JPG_DESTROY_CHN 0xc0184a01u	/* 24 б: {тип, <память канала>}           */
#define JPG_QUERY_MEM   0xc0104a02u	/* 16 б: {тип, w, h, <сколько>}           */
#define JPG_SET_CFG     0xc0104a03u	/* 16 б: {QP, 1, rate, поворот}           */
#define JPG_RELEASE     0xc0044a10u	/* 4 б:  {тип}                            */
#define JPG_TYPE 1u

/* Команды /dev/media_process. */
#define MP_BIND             0xc0104d00u	/* {src, chn, dst, chn}                   */
#define MP_UNBIND_SRC       0xc0084d02u	/* {dst, chn}: отвязать приёмник от источника. НЕ путать с 0x4d01:
					 * та снимает с источника ВСЕХ приёмников, то есть и H.264 */
#define MP_GET_STREAM_BLOCK 0xc1a04d06u	/* 416 б: ждёт до 100 тиков ядра          */
#define MP_OBJ_VPU 2u
#define MP_OBJ_JPEG 5u			/* media_object_create(5, 2) в jpeg_sys_init */
#define STREAM_JPEG 1u

/* Скорость выдачи: jpeg_rate[4] из SDK, эту ступень берёт сток. */
#define JPEG_RATE 112u
/* Прибавка к тому, что просит драйвер (для 1080p — 1 МиБ): шумный ночной кадр при качестве 99 туда не влез.
 * Кадр больше буфера драйвер отдаёт пустым. */
#define JPEG_EXTRA (1536u << 10)
#define JPEG_WAITS 2			/* ожиданий по ~1 с */

/* QP драйвера — процент от стандартной таблицы квантования (QTable в jpeg.ko, 0..98): 1 — лучшее качество, 98 —
 * худшее, у стока 50. Привычное качество переводится по формуле libjpeg; грубее 51 железо не умеет. */
#define JPEG_QP_MAX 98u
static unsigned qp_of(unsigned quality)
{
	unsigned qp = quality >= 100 ? 1 : 200 - 2 * quality;

	return qp > JPEG_QP_MAX ? JPEG_QP_MAX : qp;
}

static int jpg_fd = -1;			/* чужой: держит media_consumers */

static int jpg_cmd(unsigned long cmd, void *arg, const char *what)
{
	int rc = ioctl(jpg_fd, cmd, arg);

	if (rc != 0) {
		fprintf(stderr, "jpeg: %s: rc=0x%08x\n", what, (unsigned)rc);
		return -1;
	}
	return 0;
}

int jpeg_up(int jpgfd, unsigned w, unsigned h)
{
	uint32_t pool[3] = { 0, 0, 0 };
	uint32_t q[4] = { JPG_TYPE, w, h, 0 };

	if (jpgfd < 0 || jpg_fd >= 0)
		return -1;
	jpg_fd = jpgfd;
	if (jpg_cmd(JPG_QUERY_MEM, q, "QUERY_MEM") != 0)
		goto fail;
	q[3] += JPEG_EXTRA;
	if (buffer_malloc_withname(pool, q[3], 8, "jpeg-ch") != 0 || pool[0] == 0) {
		fprintf(stderr, "jpeg: не выделилась память канала (%u Б)\n", q[3]);
		goto fail;
	}
	{
		uint32_t c[6] = { JPG_TYPE, pool[0], pool[1], q[3], w, h };

		if (jpg_cmd(JPG_CREATE_CHN, c, "CREATE_CHN") != 0)
			goto fail;
	}
	return 0;
fail:
	jpg_fd = -1;
	return -1;
}

void jpeg_release(void)
{
	uint32_t type = JPG_TYPE;

	if (jpg_fd >= 0)
		jpg_cmd(JPG_RELEASE, &type, "RELEASE");
}

/* Слова ответа GET_STREAM: [2] тип, [3] ширина, [4] высота (округлена до 16; в самом JPEG она верная), [5] физический адрес, [6] наш, [7] длина, [8..9] PTS. */
int jpeg_shot(int mpfd, unsigned vpss_chn, unsigned quality, struct jpeg_frame *out)
{
	uint32_t cfg[4] = { qp_of(quality), 1, JPEG_RATE, 0 };
	uint32_t bind[4] = { MP_OBJ_VPU, vpss_chn, MP_OBJ_JPEG, 0 };
	uint32_t unbind[2] = { MP_OBJ_JPEG, 0 };
	uint32_t type = JPG_TYPE;
	uint32_t a[104];
	int i, rc = -1;

	if (jpg_fd < 0)
		return -1;
	ioctl(jpg_fd, JPG_RELEASE, &type);	/* опоздавший снимок прошлой попытки; обычно его нет, и это отказ */
	if (jpg_cmd(JPG_SET_CFG, cfg, "SET_CFG") != 0)
		return -1;
	rc = ioctl(mpfd, MP_BIND, bind);
	if (rc != 0) {
		fprintf(stderr, "jpeg: привязка к VPSS %u: rc=0x%08x\n", vpss_chn, (unsigned)rc);
		return -1;
	}
	for (i = 0; i < JPEG_WAITS; i++) {
		memset(a, 0, sizeof a);
		a[0] = STREAM_JPEG;
		rc = ioctl(mpfd, MP_GET_STREAM_BLOCK, a);
		if (rc == 0)
			break;
	}
	ioctl(mpfd, MP_UNBIND_SRC, unbind);
	if (rc != 0) {
		fprintf(stderr, "jpeg: снимка нет: rc=0x%08x errno=%d\n", (unsigned)rc, rc == -1 ? errno : 0);
		return -1;
	}
	out->data = (const uint8_t *)(uintptr_t)a[6];
	out->len = a[7];
	if (out->len == 0) {
		jpeg_release();
		return 1;
	}
	if (!out->data || out->len < 4 || out->data[0] != 0xff || out->data[1] != 0xd8) {
		fprintf(stderr, "jpeg: битый снимок: %u Б\n", out->len);
		jpeg_release();
		return -1;
	}
	return 0;
}

void jpeg_down(void)
{
	uint32_t c[6] = { JPG_TYPE };

	if (jpg_fd >= 0)
		jpg_cmd(JPG_DESTROY_CHN, c, "DESTROY_CHN");
	jpg_fd = -1;
}
