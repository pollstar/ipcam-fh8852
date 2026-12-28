/*
 * vpss_core.c — свой VPSS поверх /dev/isp, мимо libdsp.
 *
 * Зачем: libdsp.so шлёт команды VPSS с типом 'V' на свой дескриптор, а драйвер
 * на этой камере (V1.1.1 17.0.1) знает их только с типом 'i' (0x69) на /dev/isp.
 * Отсюда отказ 0x80094081 на FH_VPSS_SetViAttr и oops ядра следом. Сток же
 * никакого отдельного устройства VPSS не открывает: fh_vpu_init (0x336eb8)
 * открывает /dev/isp и кладёт дескриптор в [глобаль+0]. Все 56 команд VPSS
 * стока имеют тип 'i', а их номера на 100 больше библиотечных.
 *
 * Всё ниже снято с дизассемблирования стокового ipcam (doc/disasm), адреса
 * указаны при каждой команде. Память — через libvmm (buffer_malloc_withname),
 * как у стока: libvmm это тонкая обёртка над /dev/vmm и к libdsp отношения
 * не имеет.
 *
 * ПОРЯДОК ОБЯЗАТЕЛЕН. vpu_set_chn_attr в драйвере (0x11e5c) адресует контекст
 * как [глобаль+0x104] + 7056*chn + 800 + 1888*поле. Пока sys_init_mem не отдал
 * драйверу системный буфер, база нулевая, и ldr r2,[r4,#640] идёт по мусору —
 * ровно тот oops (Code: ... e5942280), что уже ловили на этой камере.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include "vpss_core.h"

/* Команды. Кодировка _IOWR('i', nr, size) — проверена разбором стока:
 * movw/movt перед каждым вызовом ioctl дают готовое 32-битное число. */
#define VPSS_QUERY_SYS_MEM  0xc0046966u /* nr=102,  4 б — FH_VPSS_QuerySysMem  0x33489c */
#define VPSS_SYS_INIT_MEM   0xc00c6964u /* nr=100, 12 б — FH_VPSS_SysInitMem   0x334b7c */
#define VPSS_QUERY_CHN_MEM  0xc0106967u /* nr=103, 16 б — FH_VPSS_QueryChnMem  0x334900 */
#define VPSS_CHN_INIT_MEM   0xc0186968u /* nr=104, 24 б — FH_VPSS_ChnInitMem   0x33497c */
#define VPSS_SET_VI_ATTR    0xc0f4696au /* nr=106, 244 б — FH_VPSS_SetViAttr   0x333c44 */
#define VPSS_SET_CHN_ATTR   0xc00c696cu /* nr=108, 12 б — FH_VPSS_SetChnAttr   0x334f38 */
#define VPSS_ENABLE         0xc0046971u /* nr=113,  4 б — FH_VPSS_Enable       0x334cac */
/* nr=107, 12 б — чтение атрибутов входа. ВАЖЕН ПОБОЧНЫЙ ЭФФЕКТ: обработчик
 * (isp.ko 0xa9a0) после vpu_get_vi_attr БЕЗУСЛОВНО зовёт vpu_unfreeze_video
 * (0x10870), а та снимает признак заморозки [группа+0x318] и включает все
 * открытые каналы через vpu_set_chn_enable(1).
 *
 * Пока [+0x318] взведён, ветка PIC_START обработчика прерывания (0x129e4)
 * НЕ обновляет текущий индекс буфера [+0x180], то есть кадр некуда девать.
 * Сток шлёт эту команду постоянно (55 раз за 30 с), мы не слали ни разу. */
#define VPSS_GET_VI_ATTR    0xc00c696bu
/* nr=121, 8 б — vpu_get_frm_ctrl_cfg (0x15da0): парное чтение к nr=120,
 * то есть та же пара полуслов «кадров / секунд».
 * Номер снят по двоичному поиску в диспетчере (0x922c): блок с вызовом
 * функции достижим только при cmd строго между 0xc0086978 и 0xc008697a.
 * Прошлый разбор приписывал функции номер 0xc00869a4 (nr=164) — по нему
 * на деле отвечает vpu_usr_set_vomode (0x12380), и это он возвращал
 * 0x80094007, который я сперва принял за отказ чтения частоты. */
#define VPSS_GET_FRM_CTRL   0xc0086979u
/* Семейство ycmean — средняя яркость кадра. ИСПРАВЛЕНИЕ прошлого разбора:
 * 0xc00469a5 это НЕ vpu_disable, а vpu_open_ycmean. Ошибка была в том, что
 * ветка 0xac04 (куда ведёт `bne` с 0x90cc) — это отказ 0x80094087, а не
 * обработчик; настоящий vpu_disable лежит на 0xac10 и отвечает на nr=114,
 * который у нас и так определён ниже.
 *
 *   nr=165 vpu_open_ycmean   (0x90d0 -> 0xf428)
 *   nr=166 vpu_close_ycmean  (0x9ec8 -> 0xf518)
 *   nr=128 vpu_get_ycmean_frame (0x9da4 -> 0xfd44), 28 б наружу
 *
 * get_ycmean_frame отказывает, пока [группа+0x248] != 1, а ставит это поле
 * именно open_ycmean. Поэтому порядок обязателен: сначала открыть. */
#define VPSS_OPEN_YCMEAN    0xc00469a5u
#define VPSS_CLOSE_YCMEAN   0xc00469a6u
#define VPSS_GET_YCMEAN     0xc01c6980u
/* nr=185, 16 б — vpu_set_ldc_cfg (0x108d4): коррекция дисторсии объектива.
 * Раскладка снята по проверкам функции и подтверждена её же сообщением
 * об ошибке: драйвер сам назвал поле и диапазон.
 *   arg[0] — признак включения; допустимы 0 и 1, больше -> отказ (0x10a44),
 *   arg[1] — ШИРИНА, от 20 до [dev+0x140]; проверяется ДАЖЕ при arg[0]==0,
 *            поэтому ноль здесь недопустим: «bLdc w:0,need:[20~1920]»,
 *   arg[2] — высота, не больше [dev+0x144],
 *   arg[3] — сила коррекции, не больше 1000.
 * Сток шлёт дважды. */
#define VPSS_SET_LDC_CFG    0xc01069b9u
/* nr=120, 8 б — vpu_set_frm_ctrl_cfg (0x15a74): ограничение частоты кадров.
 *   arg[0] — номер канала, сверяется с [глобаль+0x4c] - 1,
 *   arg[1] — УПАКОВАННАЯ ПАРА ПОЛУСЛОВ, а не одно число:
 *            младшее (uxth) — числитель, число кадров,
 *            старшее (lsr 16) — знаменатель, секунды.
 * Верхняя граница числителя — 600 * знаменатель (0x15ae4: mul 600).
 * Именно отсюда взялось «frame count:0,need:[1~0]» при обоих нулях:
 * знаменатель 0 обнулил и границу. Канал должен быть уже настроен:
 * при [канал+0x284] == 0 ветка 0x15d1c отвечает отказом. */
#define VPSS_SET_FRM_CTRL   0xc0086978u
#define VPSS_DISABLE        0xc0046972u /* nr=114 */
#define VPSS_OPEN_CHN       0xc0046973u /* nr=115 */
#define VPSS_CLOSE_CHN      0xc0046974u /* nr=116 */
#define VPSS_GET_CHN_CAP    0xc00c698eu /* nr=142, 12 б — FH_VPSS_GetChnCapality 0x334810 */
#define VPSS_QUERY_USE_CACHE 0xc00469b5u /* nr=181, 4 б — FH_VPSS_QueryUseCache 0x334870 */
#define VPSS_SET_VO_MODE    0xc00869a4u /* nr=164,  8 б */
#define VPSS_GET_CHN_FRAME  0xc0686970u /* nr=112, 104 б — FH_VPSS_GetChnFrame_Ex 0x333e90 */
#define VPSS_GET_BGM_DATA   0xc02069a0u /* nr=160,  32 б — FH_VPSS_GetBGMData, vpu_get_bgm_data в isp.ko */
#define VPSS_UNLOCK_FRAME   0xc0086976u /* nr=118,   8 б — FH_VPSS_UnlockChnFrameAdv 0x334518 */

/* Из libvmm. Заголовка в SDK нет, сигнатура и раскладка сняты с кода самой
 * библиотеки: buffer_malloc_withname (0x10c0) зовёт FH_SYS_VmmAllocEx с (r0+4)
 * и дописывает размер в [r0+8], а первое слово не трогает вовсе —
 * его заполняет уже вызывающий (это поле для виртуального адреса, которое
 * получают отдельным mmap). FH_SYS_VmmAllocEx (0x1488) отдаёт наружу ровно
 * одно слово — физический адрес.
 *
 * Кто есть кто, сказал сам драйвер: vpu_create_grp (isp.ko 0xd19c) берёт три
 * слова (ldm r7, {r0,r1,r2}) и зовёт ioremap(r0, r2). Значит ПЕРВОЕ слово —
 * физический адрес, третье — размер. Это сходится и с наблюдением: между
 * запусками первое слово постоянно (0xa2580000 для vpu-sys), а второе гуляет,
 * как и положено адресу отображения.
 *
 * Сток из буфера читает только два первых слова ([sp+32], [sp+36]), а размер
 * драйверу передаёт запрошенный, а не возвращённый, — так же делаем и мы.
 *
 * Кэшируемый вариант смещён на слово (0x1080: (r0+8), размер в [r0+12]) —
 * у него впереди ещё одно поле. Чтобы одна структура годилась обоим, держим
 * запас и читаем поля по возвращаемому варианту. */
struct vmm_buf {
	unsigned long paddr;	/* физический адрес; его драйвер отдаёт в ioremap */
	unsigned long uaddr;	/* отображение в процесс, его заполняет библиотека */
	unsigned long size;	/* размер, дописанный библиотекой */
	unsigned long spare;	/* у кэшируемого варианта поля сдвинуты на слово */
};
extern int buffer_malloc_withname(struct vmm_buf *out, unsigned long size,
				  unsigned long align, const char *name);
extern int buffer_malloc_withname_cached(struct vmm_buf *out, unsigned long size,
					 unsigned long align, const char *name);

static int vpss_fd = -1;

/* Сток выравнивает оба буфера на 8 (mov r2, #8 перед обоими вызовами). */
#define VMM_ALIGN 8

/* Трассировка последовательности команд: включается VPSS_TRACE=1 в среде.
 * Нужна, чтобы сверить ПОРЯДОК вызовов со стоком — значения регистров уже
 * сверены и совпадают, расхождение надо искать в последовательности. */
static int vpss_trace = -1;

static int vpss_ioctl(unsigned long cmd, void *arg, const char *what)
{
	int r;

	if (vpss_trace < 0)
		vpss_trace = getenv("VPSS_TRACE") != NULL;
	if (vpss_trace)
		printf("ioctl: nr=%-3lu %-18s cmd=0x%08lx\n",
		       (cmd >> 8) & 0xff, what, cmd);

	errno = 0;
	r = ioctl(vpss_fd, cmd, arg);
	if (r != 0) {
		/* Драйвер возвращает коды MPP (0x8009xxxx) прямо из ioctl.
		   Такое значение не помещается в errno, поэтому печатаем
		   и само возвращённое число, и errno по отдельности. */
		fprintf(stderr, "VPSS %s (cmd 0x%08lx): вернул %d (0x%08x), errno %d (%s)\n",
			what, cmd, r, (unsigned)r, errno,
			errno ? strerror(errno) : "не выставлен");
		return -1;
	}
	return 0;
}

int vpss_open(void)
{
	vpss_fd = open("/dev/isp", O_RDWR);
	if (vpss_fd < 0) {
		fprintf(stderr, "VPSS: /dev/isp: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

void vpss_close(void)
{
	if (vpss_fd >= 0) {
		close(vpss_fd);
		vpss_fd = -1;
	}
}

/* Системная память. Сток: QuerySysMem -> buffer_malloc_withname("vpu-sys")
 * -> SysInitMem{vaddr, paddr, size}. Имя буфера взято из .rodata 0x54128c. */
int vpss_sys_init_mem(void)
{
	unsigned long need = 0;
	struct vmm_buf buf;
	unsigned long arg[3];

	if (vpss_ioctl(VPSS_QUERY_SYS_MEM, &need, "query_sys_mem") != 0)
		return -1;
	printf("VPSS: системе нужно %lu Б (%lu КиБ)\n", need, need / 1024);
	if (need == 0) {
		fprintf(stderr, "VPSS: драйвер просит 0 Б — отказ\n");
		return -1;
	}

	memset(&buf, 0, sizeof buf);
	if (buffer_malloc_withname(&buf, need, VMM_ALIGN, "vpu-sys") != 0) {
		fprintf(stderr, "VPSS: не выделилась системная память\n");
		return -1;
	}
	printf("VPSS: vpu-sys paddr=0x%08lx uaddr=0x%08lx size=%lu\n",
	       buf.paddr, buf.uaddr, buf.size);

	/* Два первых слова буфера как есть, затем ЗАПРОШЕННЫЙ размер: сток
	 * передаёт именно его ([sp+4]), а не то, что дописала библиотека. */
	arg[0] = buf.paddr;
	arg[1] = buf.uaddr;
	arg[2] = need;
	return vpss_ioctl(VPSS_SYS_INIT_MEM, arg, "sys_init_mem");
}

/* Ёмкость канала. Драйвер возвращает два слова — сток берёт их как размеры
 * буфера канала и передаёт дальше в chn_init_mem (0x334c74..0x334c88:
 * нулевые оба слова означают «канал не нужен», такой пропускается). */
int vpss_get_chn_capality(unsigned chn, uint32_t out[2])
{
	uint32_t arg[3] = { chn, 0, 0 };

	if (vpss_ioctl(VPSS_GET_CHN_CAP, arg, "get_chn_capality") != 0)
		return -1;
	out[0] = arg[1];
	out[1] = arg[2];
	return 0;
}

/* То же, но без ругани в stderr: при обходе каналов отказ ожидаем и означает
 * лишь, что каналы кончились. */
static int vpss_get_chn_capality_quiet(unsigned chn, uint32_t out[2])
{
	uint32_t arg[3] = { chn, 0, 0 };

	if (ioctl(vpss_fd, VPSS_GET_CHN_CAP, arg) != 0)
		return -1;
	out[0] = arg[1];
	out[1] = arg[2];
	return 0;
}

/* Кэшируемость. Драйвер отвечает одним словом: не 0 — брать кэшируемый буфер. */
int vpss_query_use_cache(uint32_t *use_cache)
{
	uint32_t v = 0;

	if (vpss_ioctl(VPSS_QUERY_USE_CACHE, &v, "query_use_cache") != 0)
		return -1;
	*use_cache = v;
	return 0;
}

/* Память канала. Сток (0x33497c):
 *   sprintf(name, "%s-%d", "vpu-ch", chn)      имена из .rodata 0x5411e8/0x50c468
 *   chn > 4 -> отказ
 *   QueryChnMem{chn, cap0, cap1} -> размер приходит в четвёртое слово
 *   кэшируемый ? buffer_malloc_withname_cached : buffer_malloc_withname
 *   ChnInitMem{chn, vaddr, paddr, size, cap0, cap1}
 * Два последних слова — те самые cap0/cap1 от GetChnCapality, они проходят
 * через всю цепочку насквозь (r9/r7 в стоке живут от входа до последнего str). */
int vpss_chn_init_mem(unsigned chn, uint32_t cap0, uint32_t cap1, int use_cache)
{
	char name[32];
	uint32_t q[4] = { chn, cap0, cap1, 0 };
	struct vmm_buf buf;
	uint32_t arg[6];
	int rc;

	if (chn > VPSS_MAX_CHN) {
		fprintf(stderr, "VPSS: канал %u вне диапазона 0..%u\n",
			chn, VPSS_MAX_CHN);
		return -1;
	}
	snprintf(name, sizeof name, "%s-%d", "vpu-ch", chn);

	if (vpss_ioctl(VPSS_QUERY_CHN_MEM, q, "query_chn_mem") != 0)
		return -1;
	printf("VPSS: каналу %u нужно %u Б (%u КиБ)\n", chn, q[3], q[3] / 1024);
	if (q[3] == 0) {
		fprintf(stderr, "VPSS: драйвер просит 0 Б на канал %u — отказ\n", chn);
		return -1;
	}

	memset(&buf, 0, sizeof buf);
	rc = use_cache
		? buffer_malloc_withname_cached(&buf, q[3], VMM_ALIGN, name)
		: buffer_malloc_withname(&buf, q[3], VMM_ALIGN, name);
	if (rc != 0) {
		fprintf(stderr, "VPSS: не выделилась память канала %u\n", chn);
		return -1;
	}
	printf("VPSS: %s paddr=0x%08lx uaddr=0x%08lx size=%lu%s\n",
	       name, buf.paddr, buf.uaddr, buf.size,
	       use_cache ? " (кэшируемый)" : "");

	arg[0] = chn;
	arg[1] = (uint32_t)buf.paddr;
	arg[2] = (uint32_t)buf.uaddr;
	arg[3] = q[3];
	arg[4] = cap0;
	arg[5] = cap1;
	return vpss_ioctl(VPSS_CHN_INIT_MEM, arg, "chn_init_mem");
}

/* Полный подъём памяти, как FH_VPSS_SysInitMem у стока: система, затем цикл
 * по каналам 0..4 — у кого ёмкость нулевая, тот пропускается. */
int vpss_init_mem_all(void)
{
	uint32_t use_cache = 0;
	unsigned chn;

	if (vpss_sys_init_mem() != 0)
		return -1;
	if (vpss_query_use_cache(&use_cache) != 0)
		return -1;
	printf("VPSS: буферы каналов %s\n",
	       use_cache ? "кэшируемые" : "некэшируемые");

	/* Сколько каналов на самом деле, задаёт конфигурация драйвера: он сверяет
	 * номер с [глобаль+0x4c]-1 (vpu_chn_get_capacity, isp.ko 0x7c24), а не с
	 * константой. На этой камере принимаются 0..2, на третьем приходит EINVAL.
	 * Поэтому отказ get_chn_capality — не ошибка, а конец перечня: драйвер сам
	 * сообщает, где каналы кончились. */
	for (chn = 0; chn <= VPSS_MAX_CHN; chn++) {
		uint32_t cap[2] = { 0, 0 };

		if (vpss_get_chn_capality_quiet(chn, cap) != 0) {
			printf("VPSS: каналов всего %u (драйвер отверг %u)\n",
			       chn, chn);
			break;
		}
		if (cap[0] == 0 || cap[1] == 0) {
			printf("VPSS: канал %u не используется (%ux%u)\n",
			       chn, cap[0], cap[1]);
			continue;
		}
		printf("VPSS: канал %u ёмкость %ux%u\n", chn, cap[0], cap[1]);
		if (vpss_chn_init_mem(chn, cap[0], cap[1], use_cache != 0) != 0)
			return -1;
	}
	return 0;
}

/* Вход. Буфер 244 байта, значимы только два первых слова (0x333c44:
 * lr=[r2+0]->[sp+12], r0=[r2+4]->[sp+16], остальное не трогается).
 * Драйвер vpu_set_vi_attr (0x11904) требует оба > 15 и чётными. */
int vpss_set_vi_attr(uint32_t width, uint32_t height)
{
	uint32_t arg[244 / 4];

	if (width <= 15 || height <= 15 || (width & 1) || (height & 1)) {
		fprintf(stderr, "VPSS: вход %ux%u отвергнут: нужно >15 и чётные\n",
			width, height);
		return -1;
	}
	memset(arg, 0, sizeof arg);
	arg[0] = width;
	arg[1] = height;
	return vpss_ioctl(VPSS_SET_VI_ATTR, arg, "set_vi_attr");
}

int vpss_set_chn_attr(unsigned chn, uint32_t width, uint32_t height)
{
	uint32_t arg[3] = { chn, width, height };

	if (chn > VPSS_MAX_CHN) {
		fprintf(stderr, "VPSS: канал %u вне диапазона 0..%u\n",
			chn, VPSS_MAX_CHN);
		return -1;
	}
	return vpss_ioctl(VPSS_SET_CHN_ATTR, arg, "set_chn_attr");
}

/* Включение тракта. ОСТОРОЖНО с единственным словом аргумента: это НЕ
 * номер канала.
 *
 * Разбор vpu_enable (isp.ko 0xec38) и его вызова из обработчика (0xa20c):
 * номер канала приходит в r0 из самого обработчика, а r1 = [sp+16] —
 * это и есть скопированное из пользователя слово, то есть второй
 * аргумент. При r1 != 0 функция возвращает 0x80094007, ничего не сделав
 * (ветка 0xecbc). Именно это я и получил, передав сюда номер канала 1.
 *
 * Поэтому слово всегда нулевое. Номер канала оставлен в сигнатуре ради
 * диагностики и совместимости вызовов. */
int vpss_enable(unsigned chn)
{
	uint32_t arg = 0;

	(void)chn;
	return vpss_ioctl(VPSS_ENABLE, &arg, "enable");
}

int vpss_open_chn(unsigned chn)
{
	uint32_t arg = chn;
	return vpss_ioctl(VPSS_OPEN_CHN, &arg, "open_chn");
}

int vpss_set_vo_mode(unsigned chn, uint32_t mode)
{
	uint32_t arg[2] = { chn, mode };
	return vpss_ioctl(VPSS_SET_VO_MODE, arg, "set_vo_mode");
}

/* Забрать готовый кадр и вернуть буфер.
 *
 * Зачем это вообще нужно. Пока кадр не забран, его буфер занят, и писать
 * следующий железу некуда: вход переполняется (Vi Overflow), а драйвер по
 * переполнению сбрасывает ISP (handle_isp_interrupt, ветка бита 2 слова
 * состояния 0x0004 -> vpu_hook_reset). Отсюда и картина «обработка
 * начинается тысячи раз, а завершается десяток»: первые кадры проходят,
 * дальше буфер занят навсегда.
 *
 * Раскладка снята с FH_VPSS_GetChnFrame_Ex (0x333e90): буфер 104 байта,
 * первое слово — номер канала, +0x58 — время ожидания в мс, +0x5c — ноль.
 * Ответ железо складывает в тот же буфер; нам отсюда нужен только индекс
 * (+0x08), который возвращается обратно в UnlockChnFrameAdv.
 *
 * Сток зовёт GetChnFrame с временем ожидания 1000 мс (mov r2, #1000). */
int vpss_get_frame(unsigned chn, unsigned timeout_ms, struct vpss_frame *out)
{
	uint32_t arg[26] = {0};		/* 104 байта */

	arg[0] = chn;
	arg[22] = timeout_ms;		/* +0x58 */
	arg[23] = 0;			/* +0x5c */

	if (vpss_ioctl(VPSS_GET_CHN_FRAME, arg, "get_chn_frame") != 0)
		return -1;

	/* Раскладка ответа снята декомпиляцией vpu_get_chn_frame (0xfa10),
	 * а не угадана по обёртке: прежние поля давали мусор — в «ширине»
	 * оказывался физический адрес буфера (0xa2dce000), а «индексом»
	 * выходило 1440.
	 *
	 *   [0x18] индекс буфера  <- [канал+0x2cc], именно его берёт
	 *                            vpu_lock_buf_with_idx для блокировки
	 *   [3],[4] ширина,высота <- [канал+0x1e8], [+0x1ec]
	 *   [6],[7],[8]  плоскость 0: адрес и две добавки (0x2ec,0x2f0,0x2f4)
	 *   [9],[10],[11] плоскость 1 (0x2fc, 0x300, 0x304)
	 *   [12],[13],[14] плоскость 2 (0x30c, 0x310, 0x314)
	 *   [5]  <- [канал+0x2e0]
	 *   [2]  НЕ индекс, а число плоскостей: 4 при формате 5, иначе 1
	 *   [0x12] формат <- [канал+0x274] */
	if (out) {
		out->index = arg[0x18];
		out->width = arg[3];
		out->height = arg[4];
		out->paddr = arg[6];	/* Y */
		out->paddr_c = arg[9];	/* цветность — см. примечание ниже */
		out->planes = arg[2];
		out->format = arg[0x12];

		/* Про плоскость цветности, чтобы не искать заново.
		 *
		 * Поле [0x12] — это НЕ код пиксельного формата, а vomode,
		 * режим вывода. Драйвер берёт его не от нас, а из своей
		 * таблицы каналов (.data модуля isp, +0x134, шаг 13 слов):
		 *     канал 0 -> vomode 1, маска разрешённых 0x2
		 *     канал 1 -> vomode 1, маска 0x2
		 *     канал 2 -> vomode 5, маска 0x20
		 * Сменить режим канала 0 нельзя: маска разрешает только бит 1.
		 *
		 * По vpu_set_chn_size_and_vomode (0x2167c) при vomode 0 или 1
		 * раскладка должна быть NV12:
		 *     [канал+0x22c] = w * h        — размер Y
		 *     [канал+0x230] = w * h / 2    — размер UV
		 *
		 * ОДНАКО на камере цветности в кадре нет ни по arg[9], ни
		 * сразу за Y. Проверено замерами:
		 *   - по arg[9] (0xa3152000): ровно 128 во всех байтах;
		 *   - по paddr + w*h (0xa2fcc000) и дальше: диапазон 0..252,
		 *     средние около 80, U и V не различаются (разница 0.06 на
		 *     одном из срезов), а картинка читается как регулярный
		 *     растр, не изображение.
		 * То есть область за Y — служебные данные, а не UV.
		 *
		 * Вывод: цветность ISP сейчас не формирует вовсе, и причина
		 * не в том, откуда мы её читаем. Регистры тракта цветности
		 * (0x0a64..0x0a70, 0x0e00..0x0e0c) при этом совпадают со
		 * стоком до бита, так что искать надо в другом месте.
		 *
		 * Проверка 24.12.2025, при включённом свете в комнате
		 * (прежний вывод «сцена серая, чинить нечего» — НЕВЕРЕН,
		 * свет был включён, а цветности всё равно нет):
		 *
		 *  - в кадре 1920x1088 яркость живая (187..230, 42 градации),
		 *    цветность РОВНО 128 во всех 522240 отсчётах, без единого
		 *    отклонения;
		 *  - буфер цветности по 0x1354 при живом потоке НЕ меняется
		 *    между снимками (одинаковый md5), буфер яркости по
		 *    0x1350 — меняется. Железо пишет Y и не пишет UV;
		 *  - у стока тот же буфер заполнен (256 различных значений,
		 *    0..255) — сток цветность формирует;
		 *  - адрес и шаг UV у нас заданы верно: 0x1354 = 0xa3152000,
		 *    0x1358 = 0x07800780 (1920 для обеих плоскостей);
		 *  - vpu_calc_output_csize (0xd68c) возвращает w*h/2 при
		 *    vomode <= 1, то есть выходной тракт цветность ждёт;
		 *  - полный срез 0..0x3240 против живого стока: 110
		 *    расхождений, из них в диапазоне цвета 0x0a00..0x0e40
		 *    всего два, и оба — адрес буфера и счётчик IPF;
		 *  - байеровский шаблон (0x28, биты [1:2] и [3:4]) совпадает;
		 *  - матрица RGB->YUV (0x0a64..0x0a70) и CCM (0x0a30..0x0a40)
		 *    загружены осмысленными значениями, не нулями;
		 *  - запись стокового 0x03ff0080 в 0x0e08 (насыщенность) при
		 *    живом потоке принимается железом, но на цветность не
		 *    влияет — буфер остаётся прежним;
		 *  - кривые гаммы 0x1e00..0x1f40 (яркостная) и 0x1a44,
		 *    0x1b80, 0x1cc0 (цветовые) у НАС И У СТОКА одинаково
		 *    нулевые, то есть в этом режиме не используются;
		 *  - блок 0x0690..0x06b4 (кривая гаммы) — ЛОЖНАЯ ЗАЦЕПКА,
		 *    проверено и закрыто. Сначала показалось, что у стока он
		 *    заполнен, а у нас нулевой и запись не принимается. На
		 *    деле это БАНКОВЫЙ (теневой) регистр: при живом потоке он
		 *    колеблется, и чтение застаёт то одно, то другое. 20
		 *    быстрых чтений подряд: у нас 14 нулей и 6 верных, у
		 *    стока 15 нулей и 5 верных — ОДИНАКОВО. Прежнее
		 *    «у стока заполнен, у нас ноль» было следствием того,
		 *    что срезы сняты в разные моменты цикла банка.
		 *    Вывод: блок настроен верно, к отсутствию цветности
		 *    отношения не имеет.
		 *
		 * Важное про замеры: сравнивать одиночные чтения регистров
		 * ISP при живом потоке нельзя — часть из них банковые. Либо
		 * читать по многу раз и сравнивать распределение, либо
		 * снимать срез на остановленном конвейере.
		 *
		 * Срез переснят на ОСТАНОВЛЕННОМ конвейере — так банковые
		 * регистры не портят сравнение. Как останавливать: сбросить
		 * бит 0 в 0x0100 (pkg ctrl, 0x05 -> 0x04), выждать пару
		 * секунд. После этого 12 чтений подряд дают одно и то же, а
		 * между двумя срезами плавает всего 2 регистра (0x0030 и
		 * 0x1420) против сотен на живом конвейере. Важно: таблицы
		 * должны быть УЖЕ применены, то есть конвейер сначала пускаем
		 * обычным порядком и только потом останавливаем; с --no-start
		 * настройка не заливается и сравнивать нечего.
		 *
		 * Итог стабильного сравнения (оба на остановленном конвейере,
		 * по два среза с каждой стороны, чтобы отсеять измеряемое):
		 * 70 стабильных расхождений, и ВСЕ они вне тракта цветности —
		 * это геометрия (мы 1920x1088, сток 2560x1440), коэффициенты
		 * масштабатора 0x1230..0x124c, блоки 0x0f2c..0x0fa0 и
		 * 0x1258..0x12e8, да неиспользуемые каналы 1 и 2.
		 *
		 * В диапазоне 0x0a00..0x0e40 расхождений ровно два: 0x0aa4
		 * (адрес буфера) и 0x0c94 (счётчик статистики IPF). Все
		 * регистры тракта цветности совпадают со стоком бит в бит:
		 * матрица RGB->YUV 0x0a64..0x0a70, CCM 0x0a30, насыщенность
		 * 0x0e00..0x0e0c, баланс белого 0x0570/0x0574, байеровский
		 * шаблон 0x0028.
		 *
		 * Значит, причина отсутствия цветности НЕ в значении какого-то
		 * регистра ISP: по регистрам мы со стоком одинаковы. Искать
		 * надо в том, чего мы не делаем вовсе, — в последовательности
		 * команд драйверу (ioctl), а не в настройке железа.
		 *
		 * Последовательность ioctl СВЕРЕНА (трассировка VPSS_TRACE=1
		 * против разбора стока). Наш порядок инициализации:
		 *   query_sys_mem, sys_init_mem, query_use_cache,
		 *   (query_chn_mem, chn_init_mem) x3, set_vi_attr, enable,
		 *   set_ldc_cfg, set_chn_attr, open_chn, set_vo_mode,
		 *   set_frm_ctrl, get_frm_ctrl, get_vi_attr, open_ycmean,
		 *   get_vi_attr, далее (get_chn_frame, unlock_frame) по кругу.
		 *
		 * Команд у стока 42, у нас 17. Из 27 недостающих проверено,
		 * какие сток ЗОВЁТ на самом деле (а не просто имеет в API):
		 *   - FH_VPSS_SetYCmeanMode  — НЕ зовёт ни разу (0 вызовов),
		 *   - FH_VPSS_SetRGBPreAttr  — НЕ зовёт,
		 *   - FH_VPSS_SetDefaultScalerSize — НЕ зовёт,
		 *   - FH_VPSS_SetScalerCoeff — только через SET_API, то есть
		 *     из таблицы обработчиков, а не из тракта настройки,
		 *   - FH_VPSS_GetYCmean      — зовёт (4 раза): статистику
		 *     цветности сток читает, но это ЧТЕНИЕ, не настройка.
		 * Остальное — графы (GraphV2), буферы кадров, поворот и
		 * геттеры; к формированию цветности отношения не имеют.
		 *
		 * Проверено на камере: ycmean_4 через /proc/driver/vpu
		 * (режим 4, как требует vpu_set_ycmean_mode) на цветность
		 * кадра не влияет — U и V по-прежнему ровно 128. Это
		 * подтверждает, что ycmean — блок СТАТИСТИКИ яркости и
		 * цветности, а не источник UV в кадре.
		 *
		 * Попутно выяснено про формат канала: драйвер сам называет
		 * возможности в ответ на vofmt_0_0_0 —
		 *   «Invalid format capability![User-0x0 vs IP-0x2 --> 0x0]»
		 * То есть у канала 0 маска возможностей 0x2, единственный
		 * допустимый формат по умолчанию — 1, и vofmt_0_2_1
		 * принимается, а vofmt_0_2_0 отвергается. Наш формат 1 —
		 * единственно возможный, подменить его нечем.
		 *
		 * Ещё: colorbar_[fps] у isp.ko (внутренний генератор полос,
		 * ставится ДО инициализации) с нашей настройкой не уживается:
		 * при colorbar_25 переполнение на каждом кадре (424 overflow,
		 * 425 сбросов), кадры до канала не доходят вовсе. Как способ
		 * проверить выходной тракт в обход сенсора — не годится.
		 *
		 * ВЫХОДНОЙ ТРАКТ РАЗОБРАН ПОЛНОСТЬЮ (isp.ko):
		 *   vpu_set_chn_addr (0x145e4) — адреса, блок 0x1340:
		 *     канал 0: +0x10 = 0x1350 (Y), +0x14 = 0x1354 (UV)
		 *     канал 1: +0x1c = 0x135c (Y), +0x20 = 0x1360 (UV)
		 *     канал 2: +0x28 = 0x1368 — ОДИН адрес, цветности нет
		 *   vpu_set_chn_stride (0x144b0) — шаг, 0x1358/0x1364/0x136c
		 *   vpu_chn_enable (0x13d20) — включение в 0x0030:
		 *     бит 20 канал 0, бит 21 канал 1, бит 22 канал 2
		 *   vpu_set_chn_mode (0x14544) — режим: 0x0030 бит 9 и
		 *     0x00e8 бит 24 для канала 0
		 *   vpu_set_scale (0x143ec) — масштаб канала 0 в 0xf14
		 *     (яркость), 0xf18 и 0xf1c (две цветностные, им пишется
		 *     одно и то же значение)
		 *   vpu_calc_cdata_offset (0xd72c) — при vomode 0 или 1
		 *     смещение цветности = (w*h + 1023) & ~1023, считается
		 *     от [канал+0x1e0]/[+0x1e4], то есть от ЁМКОСТИ канала,
		 *     а не от размера кадра: и у нас, и у стока UV = Y +
		 *     0x384000 (2560*1440), что сходится.
		 * ВСЁ перечисленное у нас совпадает со стоком: биты 20/21/22
		 * и 9 в 0x0030 взведены, 0x00e8 бит 24 нулевой у обоих,
		 * масштаб 0xf14..0xf1c нулевой у обоих (1:1), адрес и шаг UV
		 * заданы. То есть выходной тракт настроен верно.
		 *
		 * ВАЖНАЯ ПОПРАВКА к выводу «сток цветность формирует».
		 * Он был сделан по содержимому буфера стока на 0xa0384000 и
		 * НЕВЕРЕН. На живом стоке (счётчики растут, 2183 -> 2259 за
		 * 3 с) буферы по 0x1350 и 0x1354 НЕ МЕНЯЮТСЯ вовсе: md5 тот
		 * же и через 4 секунды, и через несколько часов, и после
		 * перезагрузки. Причём это касается и ЯРКОСТИ: 0xa0000000
		 * тоже статичен и содержит не картинку (среднее 54.6, 55%
		 * нулей). Значит сток пишет кадры не туда, а регистры
		 * 0x1350/0x1354 у него держат какой-то другой буфер.
		 * Следовательно сравнение «у стока цветность заполнена, у нас
		 * 128» сравнивало нашу живую память с чужой статичной, и
		 * вывода о том, формирует ли сток цветность, из него не
		 * следует. Этот вопрос ОТКРЫТ заново. */
	}
	return (int)arg[0x18];
}

int vpss_release_frame(unsigned chn, uint32_t index)
{
	uint32_t arg[2] = { chn, index };
	return vpss_ioctl(VPSS_UNLOCK_FRAME, arg, "unlock_frame");
}

/* Ответ: {w, h, физ, вирт, размер, байт в строке, pts}. Номер канала драйвер не читает: всегда нулевой. */
int vpss_get_bgm(struct vpss_luma *out)
{
	uint32_t a[8] = { 0 };

	if (vpss_ioctl(VPSS_GET_BGM_DATA, a, "get_bgm_data") != 0)
		return -1;
	out->w = a[0];
	out->h = a[1];
	out->paddr = a[2];
	out->stride = a[5];
	out->pts = a[6] | (uint64_t)a[7] << 32;
	return 0;
}

/* Прочитать атрибуты входа и ЗАОДНО разморозить видео.
 *
 * Разморозка здесь — не фокус, а то, ради чего команда и зовётся: сток
 * вызывает её регулярно, и только она снимает [группа+0x318]. Значения
 * атрибутов возвращаются, если out не NULL (три слова: ширина, высота,
 * третье не разобрано). */
int vpss_get_vi_attr(uint32_t out[3])
{
	uint32_t arg[3] = { 0, 0, 0 };
	int rc = vpss_ioctl(VPSS_GET_VI_ATTR, arg, "get_vi_attr");

	if (rc == 0 && out) {
		out[0] = arg[0];
		out[1] = arg[1];
		out[2] = arg[2];
	}
	return rc;
}

/* Прочитать настройку управления кадрами (nr=164).
 * Сток зовёт её сразу после открытия каждого канала. Что именно читается,
 * не разобрано; важен сам факт обращения — повторяем порядок стока. */
int vpss_get_frm_ctrl(uint32_t out[2])
{
	uint32_t arg[2] = { 0, 0 };
	int rc = vpss_ioctl(VPSS_GET_FRM_CTRL, arg, "get_frm_ctrl");

	if (rc == 0 && out) {
		out[0] = arg[0];
		out[1] = arg[1];
	}
	return rc;
}

/* Открыть счёт средней яркости (nr=165). Без него vpu_get_ycmean_frame
 * отказывает: он требует [группа+0x248] == 1. */
int vpss_open_ycmean(void)
{
	uint32_t arg = 0;
	return vpss_ioctl(VPSS_OPEN_YCMEAN, &arg, "open_ycmean");
}

void vpss_close_ycmean(void)
{
	uint32_t arg = 0;
	ioctl(vpss_fd, VPSS_CLOSE_YCMEAN, &arg);
}

/* Забрать кадр средней яркости (nr=128). Драйвер отдаёт 28 байт:
 * три слова из [группа+0x274], три из [группа+0x284], затем [группа+0x294];
 * слова 2 и 5 драйвер пересчитывает сам из геометрии (vpu_get_ycmean_frame
 * 0xfd88..0xfdd0). Входных данных не требует, только выдаёт.
 *
 * Сток зовёт её регулярно во время потока (65 раз за 30 с). */
int vpss_get_ycmean(uint32_t out[7])
{
	uint32_t arg[7];
	int rc;

	memset(arg, 0, sizeof arg);
	rc = vpss_ioctl(VPSS_GET_YCMEAN, arg, "get_ycmean");
	if (rc == 0 && out)
		memcpy(out, arg, sizeof arg);
	return rc;
}

/* Коррекция дисторсии (nr=185): выключить, но с настоящей геометрией.
 * Ноль в ширине драйвер отвергает даже при выключенной коррекции, поэтому
 * передаём размер кадра — иначе команда просто не доходит. */
int vpss_set_ldc_off(unsigned w, unsigned h)
{
	uint32_t arg[4] = { 0, w, h, 0 };
	return vpss_ioctl(VPSS_SET_LDC_CFG, arg, "set_ldc_cfg");
}

/* Ограничение частоты кадров канала (nr=120): num кадров за den секунд.
 * Оба полуслова кладутся в одно слово; нули недопустимы, см. разбор
 * раскладки у VPSS_SET_FRM_CTRL. */
int vpss_set_frm_ctrl(unsigned chn, unsigned num, unsigned den)
{
	uint32_t arg[2] = { chn, (den << 16) | (num & 0xffff) };
	return vpss_ioctl(VPSS_SET_FRM_CTRL, arg, "set_frm_ctrl");
}

/*
 * Графический слой канала: nr=175, 72 б — FH_VPSS_SetChnGraphV2 стока
 * (0x335680), в драйвере vpu_set_chn_gosd -> vpu_set_gosd -> vpu_set_logo_reg
 * (разбор — doc/disasm/c/gosd_isp_ko.c, сторона стока — osd_stock.c).
 *
 * ЛОВУШКА: FH_VPSS_SetOsd / SetOsdAddr / OpenOsdtext, на которые указывали
 * имена, — пустышки и в нашей libdsp, и в стоке (возвращают 0xa0094007,
 * «не поддерживается»). Рабочий путь один — этот.
 *
 * Раскладка (18 слов). Имена полей драйвер называет сам в отказах
 * vpu_set_gosd; у стока структура та же, только без первого слова и с
 * переставленными enable и idx:
 *   [0] chan_idx    [1] logo_idx 0..3   [2] enable
 *   [3] бит на точку: 1, 2, 4, 8 — индексы палитры, 16, 32 — цвет напрямую
 *   [4] физадрес картинки — уходит в регистр как есть
 *   [5] прозрачный цвет включён   [6] прозрачный цвет (16 бит)
 *   [7] общая альфа включена      [8] общая альфа (8 бит)
 *   [9] тип RGB16 (3 бита); сток всегда пишет 2
 *   [10] extmode  [11] dtvmode  [12] rgbmode — по одному биту
 *   [13] ширина  [14] высота  [15] x  [16] y
 *   [17] шаг строки в байтах; сток: ((ширина * бит + 63) >> 3) & ~7
 * Драйвер проверяет, что слой целиком внутри кадра канала, и что канал
 * открыт (иначе 0x80094008). Перед записью регистров ждёт конца кадра
 * (vpu_wait_unuse), так что вызов занимает до одного кадра.
 *
 * Палитра — отдельной командой (nr=179, 524 б), при 16 битах на точку она не
 * участвует: vpss_set_gosd_palette.
 */
#define VPSS_SET_CHN_GOSD   0xc04869afu
#define GOSD_RGB16_TYPE     2u

#define VPSS_SET_GOSD_COLOR 0xc20c69b3u

uint32_t vpss_gosd_stride(uint32_t width, uint32_t bpp)
{
	return (width * bpp + 63u) >> 3 & ~7u;
}

int vpss_set_chn_gosd(unsigned chn, unsigned idx, const struct vpss_gosd *g)
{
	uint32_t arg[18] = { 0 }, bpp = g->bpp ? g->bpp : 16;

	arg[0] = chn;
	arg[1] = idx;
	arg[2] = g->enable;
	arg[3] = bpp;
	arg[4] = g->paddr;
	arg[9] = GOSD_RGB16_TYPE;
	arg[13] = g->width;
	arg[14] = g->height;
	arg[15] = g->x;
	arg[16] = g->y;
	arg[17] = vpss_gosd_stride(g->width, bpp);
	return vpss_ioctl(VPSS_SET_CHN_GOSD, arg, "set_chn_gosd");
}

/* [0] канал, [1] слой, [2] половина палитры, [3..130] 128 цветов. Сток шлёт
 * обе половины, но драйвер берёт из первой 16 слов, а вторую не пишет вовсе
 * (vpu_set_gosd_color) — шлём одну. */
int vpss_set_gosd_palette(unsigned chn, unsigned idx, const uint32_t *argb, unsigned n)
{
	uint32_t arg[131] = { chn, idx, 0 };

	memcpy(arg + 3, argb, (n > 16 ? 16 : n) * sizeof *argb);
	return vpss_ioctl(VPSS_SET_GOSD_COLOR, arg, "set_gosd_color");
}

void vpss_chn_down(unsigned chn)
{
	uint32_t arg = chn;

	ioctl(vpss_fd, VPSS_CLOSE_CHN, &arg);
	ioctl(vpss_fd, VPSS_DISABLE, &arg);
}
