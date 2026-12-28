/*
 * bgm_core.c — сравнение кадров на аппаратном блоке Fullhan: протокол /dev/bgm, снятый с bgm.ko.
 *
 * ЧТО УМЕЕТ ЧИП. Гауссовых смесей, о которых говорят имена FH_BGM_ADV_*, в FH8852V201 нет: регистр версии блока
 * отвечает 2, и bgm_get_func_def_by_workmode при ней гасит их в любом режиме (проверено: карты «не фон» приходят с
 * нулевым адресом). Остаётся одна карта: точка отличается от ОПОРНОГО кадра больше чем на 15 единиц яркости. Порог
 * постоянный. Одиночные точки отсеиваются, пятна расширяются на точку.
 *
 * Опорный — не предыдущий кадр. Драйвер хранит копию и меняет её сам раз в сотни кадров (bgm_update_bg_frm): после
 * поворота камеры карта оставалась заполненной, хотя картинка стояла. Команда REINIT делает опорным следующий
 * отданный кадр, поэтому интервал сравнения выбирает тот, кто зовёт bgm_set_ref.
 *
 * Библиотека (FH_BGM_* в libdsp) к этому модулю не подходит: она другой версии. SetCapality у неё 12 байт, драйвер
 * принимает 8; GetHWStatus — 232 против 160. Поэтому номера и раскладки взяты из самого bgm.ko (bgm_ioctrl).
 *
 * Память — один блок видеопамяти (177120 байт для 240x136), режет его драйвер (bgm_chn_mem_init).
 *
 * Канал обязательно сносить самим (DESTROY): при закрытии устройства драйвер зовёт свою функцию сноса без
 * параметра, и канал может остаться со ссылкой на уже отданную видеопамять. Поэтому же bgm_up начинает со сноса.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "bgm_core.h"

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align, const char *name);

#define BGM_SET_MODE	0xc0084200u	/* {канал, режим}, только пока канала нет */
#define BGM_QUERY_MEM	0xc0104202u	/* {канал, w, h, -> байт} */
#define BGM_CREATE	0xc0184203u	/* {канал, w, h, физ, вирт, байт} */
#define BGM_DESTROY	0xc0044204u
#define BGM_SET_ATTR	0xc0144205u	/* {канал, w, h, не используется, период сброса гауссиан — здесь их нет} */
#define BGM_START	0xc0044207u
#define BGM_STOP	0xc0044208u
#define BGM_SUBMIT	0xc0204209u	/* {канал, w, h, физ, pts, pts, 0, 0} */
#define BGM_HW_STAT	0xc0a0420au	/* {канал, ждать мс (0 — последний готовый)} -> 160 байт, см. bgm_wait */
#define BGM_REINIT	0xc004420eu

#define MODE_DIFF	2u		/* один набор буферов и только разность */
#define BGM_NOT_READY	0x800e4087u
#define WAIT_STEP_MS	2
#define WAIT_MAX_MS	200

static struct {
	int fd, chn, on;
	uint32_t w, h;
	uint32_t mem[3];		/* {физический, в процессе, размер} */
	uint32_t seq;			/* метка кадра вместо pts */
} b = { .fd = -1 };

/* Коды драйвера (0x800exxxx) приходят прямо из ioctl и в errno не помещаются. */
static int cmd(unsigned long nr, void *arg, const char *what)
{
	int r;

	errno = 0;
	r = ioctl(b.fd, nr, arg);
	if (r == 0)
		return 0;
	fprintf(stderr, "BGM %s: вернул 0x%08x, errno %d\n", what, (unsigned)r, errno);
	return -1;
}

int bgm_up(int fd, uint32_t w, uint32_t h)
{
	uint32_t q[4] = { 0, w, h, 0 }, m[2] = { 0, MODE_DIFF }, c[6] = { 0, w, h }, a[5] = { 0, w, h };
	uint32_t chn = 0;

	if (fd < 0 || w % 8)
		return -1;
	b.fd = fd;
	if (cmd(BGM_DESTROY, &chn, "destroy") || cmd(BGM_SET_MODE, m, "set_mode") || cmd(BGM_QUERY_MEM, q, "query_mem"))
		return -1;
	/* Освобождать блоки libvmm нечем, поэтому взятый однажды служит и следующему запуску. */
	if (!b.mem[1] || b.mem[2] < q[3]) {
		if (buffer_malloc_withname(b.mem, q[3], 0x400, "bgm") || !b.mem[1]) {
			fprintf(stderr, "BGM: не хватило видеопамяти, нужно %u б\n", (unsigned)q[3]);
			memset(b.mem, 0, sizeof b.mem);
			return -1;
		}
		b.mem[2] = q[3];
	}
	c[3] = b.mem[0];
	c[4] = b.mem[1];
	c[5] = b.mem[2];
	if (cmd(BGM_CREATE, c, "create"))
		return -1;
	b.chn = 1;
	b.w = w;
	b.h = h;
	if (cmd(BGM_SET_ATTR, a, "set_attr") || cmd(BGM_START, &chn, "start")) {
		bgm_down();
		return -1;
	}
	b.on = 1;
	return 0;
}

void bgm_down(void)
{
	uint32_t chn = 0;

	if (b.on)
		cmd(BGM_STOP, &chn, "stop");
	b.on = 0;
	if (b.chn)
		cmd(BGM_DESTROY, &chn, "destroy");
	b.chn = 0;
}

/*
 * Ответ, в словах: [2] w, [3] h; дальше буферы по четыре слова {физ, вирт, размер, адрес в ядре}: [4] и [8] «не фон»
 * (на этом чипе пусты), [12] число отрезков в строках, [16] отрезки, [20] и [24] разность; [34..35] pts.
 *
 * Ждать средствами драйвера нельзя: команда с ненулевым сроком сначала сбрасывает признак готовности, а железо
 * управляется за миллисекунду, и готовый результат терялся (отказ 0x800e400a, каждый десятый кадр). Поэтому берём
 * последний готовый без ожидания и узнаём свой по метке.
 */
static int run(uint32_t paddr, uint32_t a[40])
{
	uint32_t s[8] = { 0, b.w, b.h, paddr, ++b.seq };
	int rc, t;

	if (!b.on || cmd(BGM_SUBMIT, s, "submit"))
		return -1;
	for (t = 0; t < WAIT_MAX_MS; t += WAIT_STEP_MS) {
		usleep(WAIT_STEP_MS * 1000);
		memset(a, 0, 40 * sizeof *a);
		rc = ioctl(b.fd, BGM_HW_STAT, a);
		if (rc == 0 && a[34] == b.seq)
			return 0;
		if (rc && (uint32_t)rc != BGM_NOT_READY) {
			fprintf(stderr, "BGM hw_stat: вернул 0x%08x, errno %d\n", (unsigned)rc, errno);
			return -1;
		}
	}
	fprintf(stderr, "BGM: нет результата за %d мс\n", WAIT_MAX_MS);
	return -1;
}

int bgm_set_ref(uint32_t paddr)
{
	uint32_t a[40], chn = 0;

	return cmd(BGM_REINIT, &chn, "reinit") ? -1 : run(paddr, a);
}

int bgm_diff(uint32_t paddr, struct bgm_map *m)
{
	uint32_t a[40], ofs;

	if (run(paddr, a))
		return -1;
	m->w = b.w;
	m->h = b.h;
	m->stride = b.w / 8;
	ofs = a[24] - b.mem[0];
	if (a[24] < b.mem[0] || ofs > b.mem[2] || m->stride * m->h > b.mem[2] - ofs) {
		fprintf(stderr, "BGM: карта по адресу 0x%x — вне своего блока\n", (unsigned)a[24]);
		return -1;
	}
	m->bits = (const uint8_t *)(uintptr_t)(b.mem[1] + ofs);
	return 0;
}
