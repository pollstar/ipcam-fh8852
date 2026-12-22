/*
 * isp_core.c — своя реализация ISP поверх /dev/mem, по стоковой схеме.
 *
 * Зачем она вместо libisp/libispcore
 * ---------------------------------
 * Наши библиотеки V1.1.0.P12 неработоспособны на этой плате, и дело не в мелочи,
 * которую можно обойти шимом. `isp_core_get_buffer_address` требует девять
 * отображений, физадреса семи из них приходят в 72-байтовой структуре от команды
 * ioctl, на которую наш драйвер isp.ko отвечает заглушкой. Адресов этих областей
 * нет ни в драйвере, ни в стоке — в рабочей ветке малых областей не существует
 * как сущности. Подробный разбор и три отпавших обходных пути — в
 * doc/fullhan-api.md, «разбор стока объяснил тупик».
 *
 * Стоковое приложение (ISP V1.1.1 17.0.x) устроено принципиально иначе и проще:
 *
 *   mm_init()                открывает /dev/mem с O_RDWR|O_SYNC
 *   isp_mmap(0xe8400000, 0x3240)   РОВНО ОДНО отображение на всё приложение
 *   Ispp_Init / Ispf_Init    прямая запись регистров по смещениям от него
 *   pkg_init / Isp_SetMode / Chip_Adapt_Init — пустые заглушки (bx lr)
 *
 * То есть весь ISP — это один блок регистров и таблица констант. Ровно это здесь
 * и воспроизведено: libispcore не нужна, её расчёты буферов и девять областей
 * обходятся стороной, а не чинятся.
 *
 * Откуда взяты числа
 * ------------------
 * Из дизассемблирования стока, не из догадок. Таблицы регистров извлекает
 * custom/tools/gen_isp_regs.py — он исполняет линейный участок ARM-кода
 * Ispp_Init/Ispf_Init эмулятором и собирает пары «смещение -> значение»
 * (компилятор разнёс константы по парам movw/movt вперемешку со str, руками
 * их не выписать). Две кривые — гамма и LTM — лежат в .rodata, адреса в .got;
 * генератор проверяет их монотонность и падает, если адрес или длина неверны.
 * Результат — isp_regs_stock.h, 639 регистров; руками его не правят.
 *
 * Геометрия кадра сюда не входит: её считает isp_set_geometry() из разрешения
 * по формулам стоковых SetInputPicSize / SetIspPicSize / SetIspPicCut.
 *
 * Что проверено на живой камере (21.12.2026)
 * ------------------------------------------
 *   devmem 0xe8400000 = 0x5A542093   регистры отвечают, это ID ревизии
 *   devmem 0xe8400080 = 0x60502010   осмысленное значение (сток уже писал сюда)
 *   область НЕ числится в /proc/iomem — драйвер её не захватывал, mmap пройдёт
 *   окно повторяется с периодом 0x4000, так что 0x3240 укладывается внутрь
 *
 * Чего здесь нет
 * --------------
 * Автоэкспозиции, баланса белого и прочих 3A: это отдельный слой поверх
 * статистики ISP. Здесь — только вывод ISP в рабочее состояние, то есть то,
 * что в стоке делают isp_core_init и isp_core_resume до вызова ctrl_init'ов.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "isp_core.h"
#include "isp_regs_stock.h"

/* Физическая база блока регистров ISP и его длина — обе из стокового
 * isp_core_init: isp_mmap(0xe8400000, ..., 0x3240). Длина не круглая, потому
 * что это ровно столько, сколько сток отображает; округлять её вверх до
 * страницы незачем — mmap сделает это сам. */
#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u

/* Регистр ревизии: по нему проверяем, что отобразили именно ISP, а не пустоту.
 * Значение снято с живой камеры; сравнение нестрогое — младший байт может
 * отличаться между ревизиями кристалла, а старшие три опознают блок. */
#define ISP_REG_ID 0x0000u
#define ISP_ID_EXPECT 0x5A542000u
#define ISP_ID_MASK 0xFFFFF000u

/* Докуда окно реально принимает запись — выяснено на живой камере 21.12.2026:
 * до 0x1400 включительно регистры хранят записанное, с 0x1600 и дальше
 * читаются нулями и значение не удерживают, даже при пущенном конвейере
 * (ctrl=5) и при включённых isp_aclk/pix_clk (оба 214 МГц, enable_cnt=1 —
 * то есть дело не в тактировании).
 *
 * Почему это не мешает. Сверка всего стока по указателю на регистры
 * (ldr rX,[rY,#0x378]) показала: РАБОЧИЙ ISP укладывается в 0x0..0xeb0 —
 * около сотни функций, от isp_core_set_* и stat_* до ctrl_run'ов, максимум
 * у cie_ctrl (0xeb0). За 0x1400 не выходит ни одна, и из области 0x1a40+
 * никто никогда не читает: туда только пишет цикл в хвосте Ispp_Init.
 * Сама же LTM-функция стока, Ispp_Statltm_SetLogTab, — пустая заглушка
 * (bx lr). То есть эта запись в рабочей прошивке ни на что не влияет.
 *
 * Поэтому таблица LTM заливается (чтобы не расходиться со стоком), но её
 * непринятие — не ошибка, и apply() сообщает об этом отдельной строкой,
 * а не как об отказе. */
#define ISP_LIVE_LIMIT 0x1400u

/* Смещения геометрии — из стоковых SetInputPicSize/SetIspPicSize/SetIspPicCut. */
#define REG_IN_SIZE_A 0x130u
#define REG_IN_SIZE_B 0x144u
#define REG_CUT_A 0x134u
#define REG_CUT_B 0x148u
#define REG_ISP_SIZE_A 0x138u
#define REG_ISP_SIZE_B 0x14cu
#define REG_ISP_SIZE_C 0x0d0u

/* Остальное, что пишет стоковый SetIspPicSize (0x356618) помимо size_word.
 * Это блочная разбивка кадра: ISP режет картинку на блоки 32x32 и на полосы,
 * и эти регистры задают их число. Без них конвейер настроен на блочную сетку
 * от предыдущего кадра (или на нулевую после сброса). */
#define REG_BLK_W3     0x490u	/* ((h/32-1)<<24) | (((2w/3)/32-1)<<16) */
#define REG_STRIPE_0   0x500u	/* 0 */
#define REG_STRIPE_1   0x504u	/* 0 */
#define REG_STRIPE_2   0x508u	/* 0x78007800 | ((h/32-1)<<16) | (w/32-1) */
#define REG_BLK_GRID   0x4e0u	/* чтение-модификация: старшие 3 бита железа */
#define REG_BLK_GRID_1 0x4e4u	/* 0 */
#define REG_BLK_GRID_2 0x4e8u	/* 0x0001fff1 */
#define REG_LINE_A     0x2e8u	/* (w*10+7)/8, округлённое вниз до 8 */
#define REG_LINE_B     0x2f0u	/* то же со взведённым старшим битом */
#define REG_LINE_C     0x2f8u	/* 0x280 */
#define REG_LINE_D     0x300u	/* 0x80000280 */
#define REG_LINE_E     0x308u	/* ((w/4)*10+7)/8, округлённое вниз до 8 */
#define REG_LINE_F     0x310u	/* то же со взведённым старшим битом */
#define REG_LINE_G     0x318u	/* = REG_LINE_E */
#define REG_LINE_H     0x320u	/* = REG_LINE_F */
#define REG_LINE_I     0x41cu	/* ((w/4)*10+7)/8 & 0xfff8 */
#define REG_LINE_J     0xaa8u	/* = REG_LINE_I */
#define REG_LINE_K     0x648u	/* 0x80000348 */
#define REG_LINE_L     0x658u	/* 0x80000348 */

/* Полярности синхросигналов VI — биты 2..3 регистра pkg ctrl.
 * Стоковый vi_pol (0x35655c) спрашивает у сенсора атрибут "VI_POL" и, только
 * если тот ответил не -1, переписывает эти биты. */
#define REG_VI_POL_MASK 0x0du	/* bic r3,r3,#13 — биты 0, 2, 3 */
#define REG_VI_POL_SHIFT 2u

/* Пуск конвейера — стоковый Isp_PkgEnable. */
#define REG_PKG_CTRL 0x100u
#define REG_PKG_MODE 0x034u

struct isp_core {
	int memfd;
	volatile uint8_t *regs;
	uint32_t width, height;
};

static struct isp_core core = { .memfd = -1 };

/* ------------------------------------------------------------ доступ к регистрам */

static inline void wr(uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(core.regs + off) = val;
}

static inline uint32_t rd(uint32_t off)
{
	return *(volatile uint32_t *)(core.regs + off);
}

/* Заливка таблицы с проверкой. Проверять обязательно: часть окна запись не
 * принимает — читается нулями и после записи (см. ISP_LIVE_LIMIT ниже), а
 * часть регистров уже окна по разрядности (0x12345678 -> 0x12045678). Молча
 * писать в мёртвую зону нельзя: тогда «639 регистров настроено» ничего не
 * значит. Возвращает число регистров, принявших значение. */
static size_t apply(const char *name, const struct isp_reg_init *tab, size_t n)
{
	size_t ok = 0, dead = 0, masked = 0;
	uint32_t first_dead = 0;

	for (size_t i = 0; i < n; i++) {
		wr(tab[i].off, tab[i].val);
		uint32_t got = rd(tab[i].off);
		if (got == tab[i].val) {
			ok++;
		} else if (got == 0 && tab[i].val != 0) {
			if (!dead++)
				first_dead = tab[i].off;
			/* В живой области это настоящая неожиданность: называем
			 * каждый такой регистр поимённо, иначе не разобраться. */
			if (tab[i].off < ISP_LIVE_LIMIT)
				printf("isp:   [0x%04x] не принял 0x%08x\n",
				       tab[i].off, tab[i].val);
		} else {
			masked++;
			if (tab[i].off < ISP_LIVE_LIMIT && masked <= 12)
				printf("isp:   [0x%04x] = 0x%08x, записывали 0x%08x\n",
				       tab[i].off, got, tab[i].val);
		}
	}

	printf("isp: %-16s %zu из %zu принято", name, ok, n);
	if (masked)
		printf(", %zu с маскированием", masked);
	if (dead)
		printf(", %zu не принято (с 0x%04x%s)", dead, first_dead,
		       first_dead >= ISP_LIVE_LIMIT ? ", неактивная область — так и надо"
						    : ", В ЖИВОЙ ОБЛАСТИ!");
	putchar('\n');
	return ok;
}

#define APPLY(tab) apply(#tab, (tab), sizeof(tab) / sizeof((tab)[0]))

/* ------------------------------------------------------------------ отображение */

int isp_core_open(void)
{
	if (core.regs)
		return 0;

	/* O_SYNC обязателен: иначе доступ к регистрам пойдёт через кэш.
	 * Флаги ровно те же, что у стокового mm_init (0x1002). */
	core.memfd = open("/dev/mem", O_RDWR | O_SYNC);
	if (core.memfd < 0) {
		fprintf(stderr, "isp: /dev/mem: %s\n", strerror(errno));
		return -1;
	}

	void *p = mmap(NULL, ISP_REG_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
		       core.memfd, ISP_REG_PHYS);
	if (p == MAP_FAILED) {
		fprintf(stderr, "isp: mmap %#x+%#x: %s\n", ISP_REG_PHYS,
			ISP_REG_SIZE, strerror(errno));
		close(core.memfd);
		core.memfd = -1;
		return -1;
	}
	core.regs = p;

	uint32_t id = rd(ISP_REG_ID);
	if ((id & ISP_ID_MASK) != ISP_ID_EXPECT) {
		/* Не срываемся: смысл проверки — поймать неверный адрес, а не
		 * отказать незнакомой ревизии. Но молчать об этом нельзя. */
		fprintf(stderr, "isp: предупреждение: ID 0x%08x, ожидался 0x%08x "
				"по маске 0x%08x — проверьте базу регистров\n",
			id, ISP_ID_EXPECT, ISP_ID_MASK);
	} else {
		printf("isp: регистры отображены, ID 0x%08x\n", id);
	}
	return 0;
}

void isp_core_close(void)
{
	if (core.regs) {
		munmap((void *)core.regs, ISP_REG_SIZE);
		core.regs = NULL;
	}
	if (core.memfd >= 0) {
		close(core.memfd);
		core.memfd = -1;
	}
}

/* -------------------------------------------------------------------- геометрия */

/* Стоковые функции кодируют размер как (h-1)<<16 | (w-1) — см. SetInputPicSize:
 *   sub r2,r2,#1 ; sub r1,r1,#1 ; orr r2,r1,r2,lsl #16
 * Обрезка (SetIspPicCut) тем же словом, но без вычитания единицы. */
static inline uint32_t size_word(uint32_t w, uint32_t h)
{
	return ((h - 1) << 16) | (w - 1);
}

int isp_set_geometry(uint32_t width, uint32_t height)
{
	if (!core.regs)
		return -1;
	/* Поля в регистрах 13-битные (ubfx r1,r1,#0,#13 в стоковом IspInPicCfg),
	 * то есть предел 8192; но осмысленный верх для этого ISP — 1080p, см.
	 * doc/fullhan-api.md про сенсор cv2003. */
	if (!width || !height || width > 8192 || height > 8192) {
		fprintf(stderr, "isp: негодное разрешение %ux%u\n", width, height);
		return -1;
	}

	uint32_t sz = size_word(width, height);

	/* Вход сенсора. */
	wr(REG_IN_SIZE_A, sz);
	wr(REG_IN_SIZE_B, sz);

	/* Размер картинки на выходе ISP — те же w/h, сток пишет его в три места. */
	wr(REG_ISP_SIZE_A, sz);
	wr(REG_ISP_SIZE_B, sz);
	wr(REG_ISP_SIZE_C, sz);

	/* Обрезка: без обрезки это 0 по обеим осям (стоковый IspInPicCfg берёт
	 * её из полей +28/+30 конфигурации, у нас обрезки нет). */
	wr(REG_CUT_A, 0);
	wr(REG_CUT_B, 0);

	/* Блочная разбивка и длины строк. Вся арифметика снята дословно с
	 * SetIspPicSize (0x356618..0x356740) и проверена эмуляцией: для
	 * 1920x1080 даёт ровно те же числа, что считает сток.
	 *
	 * Деление на 3 сток делает умножением на 0xaaaaaaab со сдвигом на 33 —
	 * обычное целочисленное деление, компилятор просто избегает div. */
	uint32_t blk_w = width / 32 - 1;	/* r0 */
	uint32_t blk_h = height / 32 - 1;	/* r7 */
	/* umull с множителем 0xaaaaaaab даёт в старшем слове 2w/3, а не w/3:
	 * 0xaaaaaaab/2^32 = 2/3. Дальше сток сдвигает на 5 и вычитает единицу. */
	uint32_t blk_w23 = (width * 2u / 3u) / 32u - 1u;

	/* Оба поля упакованы в старшую половину (orr ip, r5, ip, lsl #16 по
	 * 0x356658), а не лежат числом в младших битах. */
	wr(REG_BLK_W3, (blk_h << 24) | (blk_w23 << 16));
	wr(REG_STRIPE_0, 0);
	wr(REG_STRIPE_1, 0);
	wr(REG_STRIPE_2, 0x78000000u | 0x7800u | (blk_h << 16) | blk_w);

	/* 0x4e0 — единственный здесь регистр чтения-модификации: старшие три
	 * бита принадлежат железу, их сток сохраняет (and ip,ip,#0xe0000000). */
	wr(REG_BLK_GRID, (rd(REG_BLK_GRID) & 0xe0000000u)
			 | 0x0f0f0000u
			 | ((blk_h << 8) & 0x00ff00u)
			 | (blk_w & 0xffu));
	wr(REG_BLK_GRID_1, 0);
	wr(REG_BLK_GRID_2, 0x0001fff1u);

	/* Длины строк в байтах: 10 бит на отсчёт, отсюда множитель 10 и деление
	 * на 8. Сток округляет вниз до восьми (bic #7) и во второй копии ставит
	 * старший бит — признак «настройка действительна». */
	uint32_t line_full = ((width * 10u) + 7u) >> 3;
	uint32_t line_q = (((width / 4u) * 10u) + 7u) >> 3;

	wr(REG_LINE_A, line_full & ~7u);
	wr(REG_LINE_B, (line_full & ~0x80000007u) | 0x80000000u);
	wr(REG_LINE_C, 0x280u);
	wr(REG_LINE_D, 0x80000280u);
	wr(REG_LINE_E, line_q & ~7u);
	wr(REG_LINE_F, (line_q & ~0x80000007u) | 0x80000000u);
	wr(REG_LINE_G, line_q & ~7u);
	wr(REG_LINE_H, (line_q & ~0x80000007u) | 0x80000000u);
	wr(REG_LINE_I, line_q & 0xfff8u);
	wr(REG_LINE_J, line_q & 0xfff8u);
	wr(REG_LINE_K, 0x80000348u);
	wr(REG_LINE_L, 0x80000348u);

	core.width = width;
	core.height = height;
	return 0;
}

/* Полярности синхросигналов VI — стоковый sensorDp_setAttribute2Isp (0x3565b4).
 * Тот зовёт два хука: vi_pol (0x35655c) и lf_yoffset (0x3565b0, пустая
 * заглушка `bx lr`). vi_pol спрашивает у сенсора атрибут "VI_POL" и правит
 * биты 2..3 регистра pkg ctrl — но ТОЛЬКО если сенсор ответил не -1.
 *
 * Стоковый драйвер cv2003 (get_sensor_attribute по 0x386ec4) знает ровно одно
 * имя — "WDR", а на "VI_POL" возвращает -1. Значит для этого сенсора шаг
 * пустой, и полярности остаются те, что задала таблица регистров. Функция
 * сделана всё равно: смысл её в том, чтобы сенсор МОГ их переопределить, и
 * другой сенсор на этой плате сможет.
 */
int isp_set_vi_pol(int (*get_attr)(char *name, uint32_t *value))
{
	uint32_t pol = 0;
	char name[] = "VI_POL";

	if (!core.regs)
		return -1;
	if (!get_attr)
		return 0;

	if (get_attr(name, &pol) == -1) {
		printf("isp: сенсор не задаёт VI_POL — полярности из таблицы\n");
		return 0;
	}

	uint32_t v = rd(REG_PKG_CTRL);
	v = (v & ~REG_VI_POL_MASK) | ((pol << REG_VI_POL_SHIFT) & REG_VI_POL_MASK);
	wr(REG_PKG_CTRL, v);
	printf("isp: полярности VI от сенсора: 0x%x, pkg ctrl = 0x%08x\n", pol, v);
	return 0;
}

/* ----------------------------------------------------------------------- запуск */

int isp_core_init(uint32_t width, uint32_t height)
{
	if (isp_core_open() < 0)
		return -1;

	/* Порядок — стоковый: сперва Ispp (постобработка), затем Ispf (фронт),
	 * затем кривые, затем геометрия, и только потом пуск конвейера.
	 * Менять его нельзя: Ispf_Init переписывает часть регистров 0x28/0x2c,
	 * которые Ispp_Init уже трогал. */
	size_t ok = 0, total = 0;
	ok += APPLY(ispp_init_regs);
	total += sizeof(ispp_init_regs) / sizeof(ispp_init_regs[0]);
	ok += APPLY(ispf_init_regs);
	total += sizeof(ispf_init_regs) / sizeof(ispf_init_regs[0]);
	ok += APPLY(isp_gamma_regs);
	total += sizeof(isp_gamma_regs) / sizeof(isp_gamma_regs[0]);
	ok += APPLY(isp_ltm_regs);
	total += sizeof(isp_ltm_regs) / sizeof(isp_ltm_regs[0]);

	if (isp_set_geometry(width, height) < 0)
		return -1;

	printf("isp: принято %zu из %zu регистров, кадр %ux%u\n",
	       ok, total, width, height);
	return 0;
}

int isp_core_start(void)
{
	if (!core.regs)
		return -1;

	/* Стоковый Isp_PkgEnable, слово в слово:
	 *   [0x100] = 4 ; [0x34] = 5 ; [0x100] |= 1 */
	wr(REG_PKG_CTRL, 4);
	wr(REG_PKG_MODE, 5);
	wr(REG_PKG_CTRL, rd(REG_PKG_CTRL) | 1);

	printf("isp: конвейер запущен (ctrl 0x%08x, mode 0x%08x)\n",
	       rd(REG_PKG_CTRL), rd(REG_PKG_MODE));
	return 0;
}

uint32_t isp_core_read(uint32_t off)
{
	return core.regs && off + 4 <= ISP_REG_SIZE ? rd(off) : 0;
}

int isp_core_write(uint32_t off, uint32_t val)
{
	if (!core.regs || off + 4 > ISP_REG_SIZE || (off & 3))
		return -1;
	wr(off, val);
	return 0;
}

/* --------------------------------------------------- буфер кадров и статистики */

/*
 * Без этого шага первое же прерывание ISP роняет ядро: обработчик
 * ispf_get_stat (isp.ko 0x1478) пишет статистику по указателю из поля
 * +0xdc глобали драйвера, а тот равен нулю.
 *
 * Цепочка снята со стока (API_ISP_MemInit, 0x344258):
 *   isp_core_get_buf_size считает размеры (память не трогает), затем один
 *   общий пул buffer_malloc_withname(size, align=0x10000, "isp"), а внутри
 *   него куски нарезает isp_malloc — обычный распределитель, не системный
 *   вызов. Отдельного буфера статистики нет: ispp_set_stat_addr (0x1124)
 *   кладёт в железо адрес кадра и адрес кадра+0x2030, то есть статистика
 *   лежит ВНУТРИ кадра, а шаг кадра равен 0x60c8.
 *
 * Размер пула посчитан эмуляцией isp_core_get_buf_size для 1920x1080 и
 * совпал с живым стоком: /proc/driver/vmm показывает блок "isp" на
 * 3016 КиБ по 0xa2f20000.
 *
 * Физадрес берём у libvmm и отдаём драйверу как есть — своих адресов тут
 * выдумывать нельзя: подстановка произвольной памяти в поля отображений
 * вешает ядро намертво (проверено, нужно снятие питания).
 */
#define ISP_POOL_BYTES	(3016u * 1024u)
#define ISP_POOL_ALIGN	0x10000u
#define ISP_FRAME_STRIDE 0x60c8u	/* шаг кадра в буфере ISPP */
#define ISP_STAT_OFFSET	0x2030u		/* статистика внутри кадра */

/* Две команды, и у каждой своя роль — разобрано по обработчикам:
 *
 *   0x40786904 (ветка isp_ioctl+0xc04, 0x52bc) — копирует 120 байт и
 *     раскладывает их в глобаль драйвера ДВУМЯ блоками по 40 байт:
 *       глобаль 0xac..0xd3 <- структура 0x00..0x27
 *       глобаль 0xd4..0xfb <- структура 0x28..0x4f
 *     Отсюда и берутся поля, из которых читает обработчик прерывания:
 *       +0xb0 физадрес кадров      <- структура +0x04
 *       +0xb4 его отображение      <- +0x08
 *       +0xb8 индекс кадра         <- +0x0c
 *       +0xd0 число кадров         <- +0x24
 *       +0xd8 размер статистики    <- +0x2c
 *       +0xdc физадрес статистики  <- +0x30
 *       +0xe0 индекс статистики    <- +0x34
 *       +0xf8 число записей        <- +0x4c
 *
 *   0x40016920 (ветка isp_ioctl+0x1234, 0x58ec) — копирует 88 байт,
 *     раскладывает поля 0x18..0x3c по регистрам ISP (0x2ec, 0x304, 0x30c,
 *     0x314 и далее) и делает ioremap области 512 Б из поля +0x3c,
 *     после чего зовёт ispp_set_stat_addr.
 *
 * Падение в ispf_get_stat лечит ПЕРВАЯ: без неё +0xdc нулевой. */
#define ISP_IOC_SET_ADDRS 0x40786904u
#define ISP_IOC_SET_BUFS  0x40016920u

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

/* Размеры кусков считает isp_core_get_buf_size (сток 0x352ed8); для
 * 1920x1080 эмуляция дала эти значения, и они совпали с эталоном:
 * сумма с выравниванием укладывается в 3016 КиБ блока "isp". */
static uint32_t buf_size_frame(uint32_t w, uint32_t h)
{
	uint32_t line = (w * 10u + 7u) >> 3;
	line = (line + 7u) & ~7u;
	return h * line;			/* 2 592 000 при 1920x1080 */
}

static uint32_t buf_size_stat(uint32_t w, uint32_t h)
{
	uint32_t line = ((w / 4u) * 10u + 7u) >> 3;
	line = (line + 7u) & ~7u;
	return (h / 4u) * line;		/* 162 000 при 1920x1080 */
}

/* Нарезка внутри пула — тот же порядок, что у стокового isp_malloc:
 * выравнивание 128 и подряд, без зазоров. */
struct pool_cut {
	uint32_t paddr, vaddr, left;
};

static int cut(struct pool_cut *pc, uint32_t size, uint32_t *pa_out)
{
	const uint32_t aligned = (size + 127u) & ~127u;

	if (aligned > pc->left) {
		fprintf(stderr, "isp: в пуле не осталось %u Б (есть %u)\n",
			aligned, pc->left);
		return -1;
	}
	*pa_out = pc->paddr;
	pc->paddr += aligned;
	pc->vaddr += aligned;
	pc->left  -= aligned;
	return 0;
}

int isp_core_alloc_bufs(int ispfd, unsigned frames)
{
	uint32_t pool[3] = { 0, 0, 0 };
	uint8_t addrs[120];	/* 0x40786904 — поля для обработчика прерывания */
	uint8_t bufs[88];	/* 0x40016920 — раскладка по регистрам ISP */
	struct pool_cut pc;
	uint32_t pa18, pa1c, pa20, pa24, pa28, pa3c, pa50, pa54;
	uint32_t sz_frame, sz_stat;
	int rc;

	if (ispfd < 0) {
		fputs("isp: буферы: /dev/isp не открыт\n", stderr);
		return -1;
	}

	rc = buffer_malloc_withname(pool, ISP_POOL_BYTES, ISP_POOL_ALIGN, "isp");
	if (rc != 0 || pool[0] == 0) {
		fprintf(stderr, "isp: пул isp (%u Б) не выделен: rc=%d paddr=0x%08x\n",
			ISP_POOL_BYTES, rc, pool[0]);
		return rc ? rc : -1;
	}

	printf("isp: пул isp paddr=0x%08x vaddr=0x%08x size=%u (%u КиБ)%s\n",
	       pool[0], pool[1], pool[2], pool[2] / 1024u,
	       pool[0] == 0xa2f20000u ? ", как у стока" : "");

	if (frames == 0)
		frames = 1;

	sz_frame = buf_size_frame(core.width ? core.width : 1920u,
				  core.height ? core.height : 1080u);
	sz_stat  = buf_size_stat(core.width ? core.width : 1920u,
				 core.height ? core.height : 1080u);

	/* Поля структуры — физадреса РАЗНЫХ кусков пула, а не один адрес на
	 * всех: сток собирает их восемью вызовами __get_phy_addr из области
	 * описателей (0x353b30..0x353b8c). Соответствие поля и куска снято
	 * по адресам описателей, а размеры — по вызовам isp_malloc:
	 *   поле 0x24 <- кадр      (размер [r5+0x00])
	 *   поле 0x18 <- статистика ([r5+0x04])
	 *   поле 0x1c <- статистика ([r5+0x08])
	 *   поле 0x20 <- буфер [r5+0x34]
	 *   поле 0x50 <- буфер [r5+0x34]
	 * Порядок нарезки сохраняем стоковый. */
	pc.paddr = pool[0];
	pc.vaddr = pool[1];
	pc.left  = pool[2];

	/* Кусков статистики ТРИ, не четыре: кадр (2 592 000) плюс три по
	 * 162 048 даёт 3 078 144 при пуле 3 088 384 — остаток 10 240 Б, куда
	 * как раз укладывается область 512 Б второй команды. Четвёртый кусок
	 * в пул не влезает, значит поля 0x20 и 0x50 делят один буфер. */
	if (cut(&pc, sz_frame, &pa24) < 0 ||	/* r4+0x1440+28 — первым */
	    cut(&pc, sz_stat,  &pa18) < 0 ||	/* r4+0x1400+44 */
	    cut(&pc, sz_stat,  &pa1c) < 0 ||	/* r4+0x1400+60 */
	    cut(&pc, sz_stat,  &pa20) < 0)	/* r4+0x1440+12 */
		return -1;
	pa50 = pa20;

	/* Остальные поля сток тоже заполняет, но их куски в разобранной
	 * цепочке не названы: отдаём им начало пула, как наименее опасное —
	 * это всё равно наша собственная память. */
	pa28 = pa24;
	pa3c = pa18;
	pa54 = pa1c;

	printf("isp: нарезка пула: кадр 0x%08x (%u Б), статистика 0x%08x/0x%08x,"
	       " осталось %u Б\n", pa24, sz_frame, pa18, pa1c, pc.left);

	/* Первая команда: поля для обработчика прерывания (ispf_get_stat
	 * читает +0xdc). Смещения — из раскладки двумя блоками по 40 байт. */
	memset(addrs, 0, sizeof addrs);
	/* +0xb0 — не буфер кадров, а буфер ЗАПИСЕЙ статистики: и
	 * ispp_get_stat (0x1304), и ispp_set_stat_addr (0x115c) считают шаг
	 * равным 0x60c8 на кадр, а полный кадр занимает 2 592 000 Б. Значит
	 * сюда идёт кусок статистики, размером frames * 0x60c8. */
	memcpy(&addrs[0x04], &pa18,    4);	/* -> +0xb0 записи статистики */
	/* Поле +0xb4 НЕ заполняем: его ведёт сам драйвер. Перед ioremap он
	 * читает оттуда прежнее отображение и делает на нём iounmap
	 * (0x5968 -> fh_ioremap -> 0x5978). Виртуальный адрес из libvmm
	 * отображением ЯДРА не является, и попытка его снять роняет
	 * __vunmap. Проверено дважды на камере. */
	/* +0xd0 задаёт и размер отображения (0x60c8 * N), и верхнюю границу
	 * индекса — но границу ВКЛЮЧИТЕЛЬНО: ispp_get_stat (0x12d0) уходит в
	 * сторону только при индексе СТРОГО большем, то есть пропускает
	 * 0..N, а отображение делает на N кадров. При N, равном числу
	 * кадров, запись по последнему индексу уходит за конец отображения
	 * (проверено: Unable to handle paging request, *pte=00000000).
	 * Поэтому даём на один больше. */
	{
		const uint32_t slots = frames + 1u;
		memcpy(&addrs[0x24], &slots, 4);	/* -> +0xd0 */
	}
	memcpy(&addrs[0x2c], &sz_stat, 4);	/* -> +0xd8 размер статистики */
	/* Поле +0xdc НЕ заполняем. Проверено на камере: туда вторая команда
	 * кладёт результат ioremap, а перед вызовом читает старое значение и
	 * делает на нём iounmap (fh_ioremap, 0x3b4). Положив туда физадрес,
	 * мы заставляем ядро размапить то, что отображением не является —
	 * падение в __vunmap из fh_ioremap (isp_ioctl+0x12bc). Физадрес для
	 * отображения приходит из структуры ВТОРОЙ команды, поле 0x3c. */
	memcpy(&addrs[0x4c], &frames,  4);	/* -> +0xf8 число записей */

	if (ioctl(ispfd, ISP_IOC_SET_ADDRS, addrs) != 0) {
		fprintf(stderr, "isp: ioctl 0x%08x (адреса): %s\n",
			ISP_IOC_SET_ADDRS, strerror(errno));
		return -1;
	}
	puts("isp: адреса буферов переданы обработчику прерывания");

	if (getenv("ISP_NO_REGS")) {
		puts("isp: вторая команда пропущена (ISP_NO_REGS)");
		return 0;
	}

	/* Вторая команда: раскладка по двенадцати регистрам ISP. Соответствие
	 * «поле -> регистр» выписано из обработчика (0x59a8..0x5ad8):
	 *   0x18 -> 0x2ec                      0x24 -> 0x2f4, 0x2fc
	 *   0x1c -> 0x304, 0x30c               0x28 -> 0x644, 0x654
	 *   0x20 -> 0x314, 0x31c, 0x418, 0xaa4 0x34 -> 0x2e4
	 *   0x3c -> ioremap 512 Б -> +0xa4, затем ispp_set_stat_addr */
	memset(bufs, 0, sizeof bufs);
	memcpy(&bufs[0x18], &pa18, 4);
	memcpy(&bufs[0x1c], &pa1c, 4);
	memcpy(&bufs[0x20], &pa20, 4);
	memcpy(&bufs[0x24], &pa24, 4);
	memcpy(&bufs[0x28], &pa28, 4);
	memcpy(&bufs[0x34], &pa18, 4);
	memcpy(&bufs[0x3c], &pa3c, 4);
	memcpy(&bufs[0x48], &pa24, 4);
	memcpy(&bufs[0x50], &pa50, 4);
	memcpy(&bufs[0x54], &pa54, 4);

	if (ioctl(ispfd, ISP_IOC_SET_BUFS, bufs) != 0) {
		fprintf(stderr, "isp: ioctl 0x%08x (регистры): %s\n",
			ISP_IOC_SET_BUFS, strerror(errno));
		return -1;
	}

	printf("isp: буферы разложены по регистрам (%u кадров)\n", frames);
	return 0;
}
