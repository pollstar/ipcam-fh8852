/* Кодер H.264: настройка на /dev/enc, привязка и поток на /dev/media_process.
 *
 * ЗАЧЕМ ЭТО ПРОБНИКУ ISP. Сравнение трасс показало, что у стока в
 * середине каждого кадра идут события кольцевого буфера (LP_WRSET,
 * LP_DROP), которых у нас нет ни одного, а кадры встают после первых
 * двух-шести. Разбор показал, откуда эти события берутся:
 *
 *   vpu_handle_loopbuf_irq (isp.ko 0x291d0) по биту статуса зовёт
 *   vpu_send_loopbuf2veu — «отдать кадр в кодер»;
 *   а зовут его vpu_loopbuf_veu_irq (0x192c8) и vpu_loopbuf_jpg_irq
 *   (0x192f0) — обе экспортируются и вызываются ИЗ enc.ko, где есть
 *   парные hhe_loopbuf_start/end/reset/drop.
 *
 * То есть поток кадров держится на замкнутой петле «ISP -> кольцевой
 * буфер -> кодер -> прерывание обратно в VPU». Кодер, обработав кадр,
 * прерыванием сообщает о готовности принять следующий. Пока кодер не
 * настроен и не запущен, петля разомкнута.
 *
 * ПРОВЕРЯЕМАЯ ВЕРСИЯ: если дело в этом, после запуска кодера счётчик
 * ISPP PIC_END перестанет замирать на единицах, а в трассе появятся
 * LP_*. Если кадры всё равно встанут — версия неверна, и это тоже
 * ответ.
 *
 * ОТКУДА ВЗЯТА ПОСЛЕДОВАТЕЛЬНОСТЬ. Вся она уже отлажена на этой самой
 * камере пробником firstframe.c: номера команд, раскладки структур и
 * допустимые значения полей проверены своим вызовом, а не взяты из
 * таблиц. Здесь тот же код, вынесенный в модуль, чтобы им мог
 * пользоваться и ispown. Подробности ловушек — в комментариях ниже и
 * в firstframe.c.
 */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <sys/ioctl.h>

#include "venc_core.h"

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

/* Команды /dev/enc. Размер зашит в номер: (cmd>>16)&0x3fff.
 *
 * ЛОВУШКА, стоившая целого захода: эвристическая таблица
 * doc/fh_ioctl.txt даёт для nr=1 номер 0xc0045401 (4 байта), а
 * настоящий GET_SYS_SIZE — 0xc0085401 (8 байт). Из-за одной этой
 * цифры тракт выглядел «несовместимым по версиям MPP», пока номер не
 * сверили с кодом вызывающей функции. Номера ниже проверены вызовом. */
#define ENC_SET_SYS_ADDR   0xc00c5400u	/* 12 б: {phys, 0, size}                     */
#define ENC_GET_SYS_SIZE   0xc0085401u	/* 8 б:  {size, cached} <- сколько нужно     */
#define ENC_QUERY_CHN_MEM  0xc0145402u	/* 20 б: {chan, <out>, w, h, codec}          */
#define ENC_CREATE_CHN     0xc01c5403u	/* 28 б: {chan, phys, virt, size, w, h, cdc} */
#define ENC_SET_CHN_CONFIG 0xc0485405u	/* 72 б: без него канал не кодирует          */
#define ENC_SET_RC_ATTR    0xc06c540cu	/* 108 б: канал + 26 слов битрейта           */
#define ENC_CHANGE_RC      0xc02c540eu	/* 44 б: канал + 10 слов, без остановки      */
#define ENC_START_RECV     0xc0045407u	/* 4 б:  &chan — начать приём картинки       */
#define ENC_STOP_RECV      0xc0045408u	/* 4 б:  &chan — ждёт простоя канала до 100 мс */
#define ENC_RELEASE_STREAM 0xc004540au	/* 4 б:  &chan — снять голову очереди        */
#define ENC_REQUEST_IDR    0xc004540bu	/* 4 б:  &chan — следующий кадр ключевой     */

/* Команды /dev/media_process. Номера и раскладки сверены дважды: по стоковым
 * FH_SYS_BindVpu2Enc / FH_VENC_GetStream_Block / _VENC_HandleStream и по
 * media_ioctl в media_process.ko. */
#define MP_BIND             0xc0104d00u	/* 16 б: {src, chn, dst, chn}                */
#define MP_UNBIND_DST       0xc0084d01u	/* 8 б:  {dst, chn}                          */
#define MP_GET_STREAM_BLOCK 0xc1a04d06u	/* 416 б: ждёт до 100 тиков ядра             */

/* Общее для настройки и смены битрейта на ходу. */
#define VENC_QP_MIN 10u
#define VENC_QP_MAX 50u
#define VENC_I_PROP 5u
#define VENC_P_PROP 1u
#define VENC_MAXRATE_PCT 200u		/* драйвер требует 110..800 */

#define MP_OBJ_VPU 2u			/* источник: канал VPSS */
#define MP_OBJ_ENC 4u			/* приёмник: hhe_set_chn_config
					 * регистрирует канал под этим номером */
#define STREAM_H264 4u			/* маска типа потока в GET_STREAM */

#define MPP_NO_STREAM 0x81014084u	/* очередь пуста */

/* codec в структурах драйвера: 0 = H.264, 1 = H.265. Это НЕ маска
 * enc_type (0x14/0x28) — та живёт уровнем выше, в библиотеке. */
#define CODEC_H264 0u

static int enc_fd = -1;
static int mp_fd = -1;		/* чужой: media_process держит media_consumers */
static int chn_ready = -1;	/* номер настроенного канала или -1 */
static unsigned fps_cur;
static int chn_started;		/* приём картинки пущен */
static int chn_bound;		/* канал привязан к VPSS */

/* Коды MPP возвращаются прямо из ioctl, а errno при этом не выставлен:
 * strerror на них печатает чушь (0x8009400a выглядит как EINVAL).
 * Поэтому расшифровываем старший байт сами. */
static const char *mpp_who(int rc)
{
	switch (((unsigned)rc >> 24) & 0xff) {
	case 0x80: return "MPP/ISP";
	case 0x81: return "драйвер";
	case 0xa0:
	case 0xa1: return "библиотека";
	default:   return "?";
	}
}

static int enc_cmd(unsigned long cmd, void *arg, const char *what)
{
	int rc = ioctl(enc_fd, cmd, arg);

	if (rc != 0) {
		fprintf(stderr, "кодер: %s (0x%08lx): rc=0x%08x (%s)\n",
			what, cmd, (unsigned)rc, mpp_who(rc));
		return -1;
	}
	return 0;
}

/* Сколько памяти нужно каналу под заданный кадр. Ответ приходит во
 * ВТОРОМ слове структуры. Считается ДО создания канала, так что
 * спрашивать безопасно. */
static uint32_t query_chn_mem(unsigned chn, uint32_t w, uint32_t h)
{
	uint32_t b[5];

	memset(b, 0, sizeof b);
	b[0] = chn;
	b[2] = w;
	b[3] = h;
	b[4] = CODEC_H264;
	if (ioctl(enc_fd, ENC_QUERY_CHN_MEM, b) != 0)
		return 0;
	return b[1];
}

/* Поднимает кодер: системная память, канал, настройка. Пуск — venc_start.
 *
 * ПОРЯДОК. Тут две разные вещи, и их легко спутать.
 *
 * 1. ОТКРЫТИЕ. /dev/media_process обязан быть открыт ДО /dev/enc.
 *    Замерено на чистой системе, одним запуском, двумя порядками:
 *    enc первым -> open даёт EPERM, и в dmesg НЕТ ни строки
 *    «ENC HW IRQ» (отказ даже не доходит до hhe_open); сперва
 *    media_process -> открываются оба. Причина: hhe_open зовёт
 *    fh_veu_register_interrupt, та шлёт сопроцессору команду
 *    0x00144307 через vbus_mesg_write и без общего слоя
 *    media_process получает 0x8042FFD4, а hhe_open возвращает -1,
 *    что ядро отдаёт как EPERM. Сток держит media_process открытым
 *    всегда, поэтому у него кодер открывается без хлопот.
 *
 * 2. НАСТРОЙКА. Открывать media_process ВНУТРИ настройки кодера
 *    нельзя: между SET_SYS_ADDR и настройкой канала это ломает
 *    SET_CHN_CONFIG кодом 0x81014102. Именно об этом правило в
 *    памяти проекта (st426-venc-device-order), и оно про ioctl, а
 *    не про open.
 *
 * Одно с другим мирится просто: media_process открывается один раз
 * до venc_up() и держится до конца работы.
 *
 * Возвращает 0 при успехе. */
int venc_up(const struct venc_cfg *c)
{
	const unsigned chn = c->chn;
	const uint32_t w = c->w, h = c->h;
	uint32_t sys[2] = { 0, 0 };
	uint32_t pool[3] = { 0, 0, 0 };
	uint32_t need;

	if (enc_fd >= 0) {
		fputs("кодер: уже поднят\n", stderr);
		return -1;
	}

	enc_fd = open("/dev/enc", O_RDWR);
	if (enc_fd < 0) {
		fprintf(stderr, "кодер: /dev/enc не открылся: %s"
			" (загружен ли enc.ko?)\n", strerror(errno));
		return -1;
	}

	/* 1. Системная память кодера. Это те же три шага, что делает
	 * вендорская _VENC_SysInit, но с правильным номером ioctl: её
	 * собственный вызов (сборка 2021) шлёт GET_SYS_SIZE четырьмя
	 * байтами, а драйвер ждёт восемь, отчего FH_SYS_Init_Post даёт
	 * 0x81024087 и пишет в dmesg «[VENC]hhe_sys_init:
	 * [INVALID_PARAM]sys-mem=null». Сам драйвер исправен. */
	if (enc_cmd(ENC_GET_SYS_SIZE, sys, "GET_SYS_SIZE") != 0)
		goto fail;
	printf("кодер: системе нужно %u Б (%.2f МиБ), cached=%u\n",
	       sys[0], sys[0] / 1048576.0, sys[1]);
	if (sys[0] == 0) {
		fputs("кодер: драйвер просит 0 Б — отказ\n", stderr);
		goto fail;
	}

	if (buffer_malloc_withname(pool, sys[0], 8, "venc-sys") != 0
	    || pool[0] == 0) {
		fprintf(stderr, "кодер: не выделилась системная память (%u Б)\n",
			sys[0]);
		goto fail;
	}
	printf("кодер: venc-sys paddr=0x%08x vaddr=0x%08x\n", pool[0], pool[1]);

	{
		/* Второе слово — адрес пула в нашем процессе. Раньше здесь был
		 * ноль, и драйвер это принимал: память кодер берёт по
		 * физическому. Но адреса NAL в GET_STREAM он считает как
		 * «это слово + смещение в пуле», и с нулём они бессмысленны.
		 * Сток передаёт виртуальный (_VENC_SysInit, 0x33de50). */
		uint32_t arg[3] = { pool[0], pool[1], sys[0] };

		if (enc_cmd(ENC_SET_SYS_ADDR, arg, "SET_SYS_ADDR") != 0)
			goto fail;
	}

	/* 2. Память канала и его создание. */
	need = query_chn_mem(chn, w, h);
	if (need == 0) {
		fprintf(stderr, "кодер: QUERY_CHN_MEM отказал для %ux%u\n", w, h);
		goto fail;
	}
	printf("кодер: каналу %u нужно %u Б (%.2f МиБ)\n", chn, need,
	       need / 1048576.0);

	memset(pool, 0, sizeof pool);
	if (buffer_malloc_withname(pool, need, 8, "venc-ch0") != 0
	    || pool[0] == 0) {
		fprintf(stderr, "кодер: не выделилась память канала (%u Б)\n", need);
		goto fail;
	}
	printf("кодер: venc-ch%u paddr=0x%08x vaddr=0x%08x\n", chn, pool[0], pool[1]);

	{
		uint32_t c[7] = { chn, pool[0], pool[1], need, w, h, CODEC_H264 };

		if (enc_cmd(ENC_CREATE_CHN, c, "CREATE_CHN") != 0)
			goto fail;
	}
	printf("кодер: канал %u создан (%ux%u, H.264)\n", chn, w, h);

	/* 3. Настройка канала, 72 байта = 18 слов. Без неё канал не
	 * кодирует и не привязывается. Диапазоны полей сняты перебором,
	 * имена — из сообщений драйвера в dmesg (он сам называет поле и
	 * диапазон при недопустимом значении):
	 *   слово 1 — codec здесь МАСКА (4 = H.264, 8 = H.265), а не 0/1
	 *             как в CREATE_CHN;
	 *   слово 7 — profile только 66/77/100 ([H264]profile(N) not
	 *             support!);
	 *   слово 9, старшие 16 бит — frame time, обязан быть != 0
	 *             (драйвер: need:[1~65535]). */
	{
		uint32_t cfg[18];

		memset(cfg, 0, sizeof cfg);
		cfg[0] = chn;
		cfg[1] = 4;			/* маска H.264        */
		cfg[2] = w;  cfg[3] = h;
		cfg[4] = w;  cfg[5] = h;
		cfg[6] = c->gop;		/* gop, ненулевой     */
		cfg[7] = c->profile;		/* 66, 77 или 100     */
		cfg[8] = 35;			/* init qp, меньше 52 */
		cfg[9] = c->fps | (1u << 16);	/* fps | frame time   */
		if (enc_cmd(ENC_SET_CHN_CONFIG, cfg, "SET_CHN_CONFIG") != 0)
			goto fail;
	}

	/* 4. Битрейт, 108 байт = 27 слов. Раскладка снята с hhe_rc_init (enc.ko)
	 * и совпадает со стоковой _VENC_SetRCAttr (0x33e228, ветка CBR), оттуда
	 * же умолчания в хвосте.
	 *
	 * ОШИБКА, жившая здесь раньше: «работает только hw_rc_type = 2». Тип 2 —
	 * это фиксированный QP, и hhe_rc_init для него возвращает 0, не проверяя
	 * ни одного поля. Остальные типы отказывали из-за сдвинутой раскладки, а
	 * не из-за типа. С типом 2 поток шёл 7.4 Мбит/с при заданных 2. */
	{
		uint32_t r[27];

		memset(r, 0, sizeof r);
		r[0]  = chn;
		r[1]  = 0;			/* CBR (1 VBR, 2 фикс. QP)     */
		r[5]  = 35;			/* начальный QP                */
		r[6]  = VENC_QP_MIN;		/* I: наименьший, наибольший   */
		r[7]  = VENC_QP_MAX;
		r[8]  = VENC_QP_MIN;		/* P: то же                    */
		r[9]  = VENC_QP_MAX;
		r[10] = 8;			/* max_delay, 1..60            */
		r[12] = c->fps | (1u << 16);	/* кадров | за столько секунд  */
		r[13] = c->kbps * 1024;		/* бит/с, 0x4000..0x25800000   */
		r[14] = VENC_I_PROP;		/* доли битов I и P            */
		r[15] = VENC_P_PROP;
		r[17] = VENC_MAXRATE_PCT;
		r[18] = 30;
		r[19] = 34;
		r[21] = (uint32_t)-2;		/* сдвиг QP между I и P        */
		r[23] = 32;
		r[24] = 30;
		r[25] = 2000;
		r[26] = 4000;
		if (enc_cmd(ENC_SET_RC_ATTR, r, "SET_RC_ATTR") != 0)
			goto fail;
	}
	fps_cur = c->fps;
	chn_ready = (int)chn;
	return 0;

fail:
	close(enc_fd);
	enc_fd = -1;
	return -1;
}

/* Привязывает канал VPSS к каналу кодера и пускает приём картинки.
 *
 * Привязка — это и есть тракт данных: isp.ko отдаёт готовый кадр через
 * media_object_send, а тот обходит список привязанных приёмников и зовёт у
 * каждого hhe_handle_data. Прежний вывод «media_bind только ведёт учёт»
 * неверен — список, который он заполняет, и читает отправитель.
 *
 * Порядок: SET_CHN_CONFIG (регистрирует приёмник) -> bind -> START. */
int venc_start(int mpfd, unsigned vpss_chn)
{
	uint32_t b[4] = { MP_OBJ_VPU, vpss_chn, MP_OBJ_ENC, (uint32_t)chn_ready };
	uint32_t arg = (uint32_t)chn_ready;
	int rc;

	if (enc_fd < 0 || chn_ready < 0)
		return -1;
	rc = ioctl(mpfd, MP_BIND, b);
	if (rc != 0) {
		fprintf(stderr, "кодер: привязка VPSS %u -> VENC %d: rc=0x%08x\n",
			vpss_chn, chn_ready, (unsigned)rc);
		return -1;
	}
	mp_fd = mpfd;
	chn_bound = 1;
	if (enc_cmd(ENC_START_RECV, &arg, "START_RECV_PIC") != 0)
		return -1;
	chn_started = 1;
	return 0;
}

/* Голова очереди готовых кадров. 1 — кадр есть, 0 — за ~100 тиков не
 * пришёл, -1 — сбой.
 *
 * Драйвер кадр НЕ снимает: до venc_release повторный вызов вернёт его же.
 * Очередь одна на все каналы H.264, первое слово запроса — маска типа.
 *
 * Слова ответа: [3] канал, [4] число NAL, [5] тип кадра (2 — IDR),
 * [6] физический адрес, [7] наш, [8] длина, [10..11] PTS в мкс, с 12-го по четыре
 * слова на NAL: {тип NAL, физический, наш адрес, длина}. */
int venc_get(struct venc_stream *out)
{
	uint32_t a[104];
	unsigned i;
	int rc;

	if (!chn_started)
		return -1;
	memset(a, 0, sizeof a);
	a[0] = STREAM_H264;
	rc = ioctl(mp_fd, MP_GET_STREAM_BLOCK, a);
	if (rc != 0) {
		/* Таймаут ожидания приходит своим кодом (0x8101400a), а
		 * прерванное сигналом ожидание — -1. Кадра нет ни там, ни там. */
		if ((unsigned)rc == MPP_NO_STREAM || (unsigned)rc == 0x8101400au
		    || (rc == -1 && (errno == EINTR || errno == ERESTART)))
			return 0;
		fprintf(stderr, "кодер: GET_STREAM: rc=0x%08x errno=%d\n",
			(unsigned)rc, rc == -1 ? errno : 0);
		return -1;
	}
	memset(out, 0, sizeof *out);
	out->chn = a[3];
	out->nnal = a[4];
	out->key = a[5] == 2;
	out->type = a[5];
	out->len = a[8];
	out->pts_us = (uint64_t)a[11] << 32 | a[10];
	if (out->nnal > VENC_MAX_NAL) {
		fprintf(stderr, "кодер: %u NAL в кадре, больше %u\n",
			out->nnal, VENC_MAX_NAL);
		venc_release(out);
		return -1;
	}
	for (i = 0; i < out->nnal; i++) {
		out->nal[i].type = a[12 + i * 4];
		out->nal[i].data = (const uint8_t *)(uintptr_t)a[14 + i * 4];
		out->nal[i].len = a[15 + i * 4];
	}
	return 1;
}

void venc_release(const struct venc_stream *s)
{
	uint32_t arg = s->chn;

	enc_cmd(ENC_RELEASE_STREAM, &arg, "RELEASE_STREAM");
}

int venc_request_idr(void)
{
	uint32_t arg = (uint32_t)chn_ready;

	return enc_fd < 0 ? -1 : enc_cmd(ENC_REQUEST_IDR, &arg, "REQUEST_IDR");
}

/* Новый битрейт на ходу. Слова — по hhe_rc_change. */
int venc_set_bitrate(unsigned kbps)
{
	uint32_t r[11] = { (uint32_t)chn_ready, kbps * 1024,
			   fps_cur | (1u << 16),
			   VENC_QP_MIN, VENC_QP_MAX, VENC_QP_MIN, VENC_QP_MAX,
			   VENC_I_PROP, VENC_P_PROP, VENC_MAXRATE_PCT, 0 };

	return enc_fd < 0 ? -1 : enc_cmd(ENC_CHANGE_RC, r, "CHANGE_RC");
}

/* Останавливает приём и снимает привязку. Звать ДО закрытия канала VPSS. */
void venc_stop(void)
{
	uint32_t arg = (uint32_t)chn_ready;
	uint32_t u[2] = { MP_OBJ_ENC, (uint32_t)chn_ready };

	if (chn_started)
		enc_cmd(ENC_STOP_RECV, &arg, "STOP_RECV_PIC");
	chn_started = 0;
	if (chn_bound && ioctl(mp_fd, MP_UNBIND_DST, u) != 0)
		fputs("кодер: привязка не снялась\n", stderr);
	chn_bound = 0;
}

/* Закрывает кодер. Безопасно звать повторно и без venc_up. Память каналов
 * драйвер освобождает сам при закрытии последнего дескриптора. */
void venc_down(void)
{
	venc_stop();
	if (enc_fd >= 0) {
		close(enc_fd);
		enc_fd = -1;
	}
	chn_ready = -1;
}
