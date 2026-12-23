/* Настройка и запуск кодера H.264 на /dev/enc.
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
#define ENC_START_RECV     0xc0045407u	/* 4 б:  &chan — начать приём картинки       */

/* codec в структурах драйвера: 0 = H.264, 1 = H.265. Это НЕ маска
 * enc_type (0x14/0x28) — та живёт уровнем выше, в библиотеке. */
#define CODEC_H264 0u

static int enc_fd = -1;
static int chn_started = -1;	/* номер запущенного канала или -1 */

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

/* Поднимает кодер целиком: системная память, канал, настройка, пуск.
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
int venc_up(unsigned chn, uint32_t w, uint32_t h)
{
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
		uint32_t arg[3] = { pool[0], 0, sys[0] };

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
		cfg[6] = 25;			/* gop, ненулевой     */
		cfg[7] = 66;			/* profile baseline   */
		cfg[8] = 35;			/* init qp, меньше 52 */
		cfg[9] = 25u | (1u << 16);	/* fps | frame time   */
		if (enc_cmd(ENC_SET_CHN_CONFIG, cfg, "SET_CHN_CONFIG") != 0)
			goto fail;
	}

	/* 4. Битрейт, 108 байт = 27 слов (канал первым, дальше 26 слов).
	 * На ЭТОМ чипе работает только hw_rc_type = 2 — остальные 0..6
	 * дают 0x81024003. Слово 12 — max_delay, драйвер требует 1..60.
	 * Это расходится с раскладкой из стороннего разбора прошивки 2024
	 * (pavliha/fh8852v201-dump), где в слове 12 стоит min_qp: там
	 * другая сборка, поэтому раскладку проверяем своим вызовом. */
	{
		uint32_t rc_attr[27];

		memset(rc_attr, 0, sizeof rc_attr);
		rc_attr[0]  = chn;
		rc_attr[1]  = 2;	/* hw_rc_type: единственный рабочий */
		rc_attr[3]  = 1024;	/* битрейт, кбит/с                  */
		rc_attr[7]  = 25;	/* framerate_num                    */
		rc_attr[8]  = 1;	/* framerate_den                    */
		rc_attr[9]  = 25;	/* gop                              */
		rc_attr[12] = 25;	/* max_delay, 1..60                 */
		if (enc_cmd(ENC_SET_RC_ATTR, rc_attr, "SET_RC_ATTR") != 0)
			goto fail;
	}

	/* 5. Пуск приёма картинки. После него кодер ждёт кадры и, по
	 * проверяемой версии, начинает слать прерывания кольцевого
	 * буфера. */
	{
		uint32_t arg = chn;

		if (enc_cmd(ENC_START_RECV, &arg, "START_RECV_PIC") != 0)
			goto fail;
	}
	chn_started = (int)chn;
	printf("кодер: канал %u запущен, ждёт картинку (CBR 1024 кбит/с, 25 к/с)\n",
	       chn);
	return 0;

fail:
	close(enc_fd);
	enc_fd = -1;
	return -1;
}

/* Закрывает кодер. Безопасно звать повторно и без venc_up.
 *
 * Канал намеренно НЕ останавливаем отдельной командой: номер
 * STOP_RECV_PIC своим вызовом не проверен, а перебирать номера ioctl
 * на этой камере нельзя — ядро падает. Закрытия дескриптора
 * достаточно: hhe_release в драйвере снимает всё сам (видно в трассе
 * при завершении пробника). */
void venc_down(void)
{
	if (enc_fd >= 0) {
		close(enc_fd);
		enc_fd = -1;
	}
	chn_started = -1;
}

int venc_fd(void)
{
	return enc_fd;
}
