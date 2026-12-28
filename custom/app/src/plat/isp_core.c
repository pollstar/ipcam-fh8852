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

/* Маска включённых модулей обработки: стоковый
 * isp_common_set_ipb_module_cfg (0x357c58) кладёт в неё слово из
 * настроек целиком. Послезагрузочное значение отличается от стокового
 * двумя битами: 0 (сток ставит) и 13 (сток сбрасывает). */
#define REG_IPB_MODULES 0x030u
#define IPB_MODULES_STOCK 0x00fedf83u

/* Боковая граница и насыщенность: стоковый setSideBoundaryAndSatParam
 * (0x362b34) правит в этом регистре бит 3, беря его из бита 1 байта
 * +0xc34 структуры настроек. У стока этот бит нулевой. */
#define REG_SIDE_SAT 0x590u
#define REG_WB_GAIN_LO 0x570u	/* коэффициенты баланса белого, позиции 0 и 1 */
#define REG_WB_GAIN_HI 0x574u	/* позиции 2 и 3 */

/* Уровень чёрного: стоковый isp_core_set_blc_init_cfg (0x354cd0) кладёт одно
 * 16-битное значение в оба полуслова обоих регистров. */
#define REG_BLC_A 0x13cu
#define REG_BLC_B 0x140u
#define BLC_CV2003 0x00300030u

#define REG_BYPASS_A 0x028u	/* биты обхода модулей: 1 = модуль выключен */
#define BYPASS_A_DRC (1u << 22)
#define BYPASS_A_NR3D (1u << 16)
#define BYPASS_A_NR2D (1u << 17)
#define REG_BYPASS_B 0x02cu
#define BYPASS_B_YNR (1u << 3)
#define BAYER_MASK (3u << 3)	/* там же: байеровский шаблон, биты 3..4 */
#define REG_CHROMA_MODE 0xe0cu
#define CHROMA_MONO 1u		/* 1 = ч/б, U и V ровно 128 */

/* Окна статистики: стоковый setStatWinSize (0x3646ac) пишет ровно эти
 * восемь регистров двумя одинаковыми наборами. */
#define REG_STATWIN_A0 0x2acu	/* (поле3 << 16) | (поле2 << 8) | поле1 */
#define REG_STATWIN_A1 0x2b0u
#define REG_STATWIN_A2 0x2b4u
#define REG_STATWIN_A3 0x2b8u
#define REG_STATWIN_A4 0x2bcu
#define REG_STATWIN_B0 0x2d0u	/* второй набор, те же значения */
#define REG_STATWIN_B1 0x2d4u
#define REG_STATWIN_B2 0x2d8u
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

/* Сброс ядра ISP: стоковый isp_core_system_reset (0x3528fc). Правит два
 * поля, читая-изменяя-записывая, и больше ничего не делает. */
#define REG_SYS_RESET_A 0x0f0u	/* биты 4..5 -> 1: выбор источника */
#define REG_SYS_RESET_B 0x0f4u	/* биты 0..1 -> 2: режим работы */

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
/* Переключатель для проверки версии: при 1 недостающие регистры не
 * применяются. Ставится ключом --no-extra-regs, см. isp_core_no_extra(). */
static int no_extra;
static int no_gamma;
static int no_curve3;
static int no_ispp;
static int no_ispf;

void isp_core_no_gamma(int on)
{
	no_gamma = on ? 1 : 0;
}

/* Чёрно-белый режим: ночь с ИК-подсветкой. Сам регистр пишет apply_mono. */
static int mono;
static void apply_mono(void);
void isp_core_mono(int on)
{
	mono = on ? 1 : 0;
	apply_mono();
}

/* Тональная компрессия (--drc). По умолчанию выключена: белит кадр. */
static int use_drc;
void isp_core_drc(int on) { use_drc = on; }

void isp_core_no_curve3(int on)
{
	no_curve3 = on ? 1 : 0;
}

void isp_core_no_ispp(int on)
{
	no_ispp = on ? 1 : 0;
}

void isp_core_no_ispf(int on)
{
	no_ispf = on ? 1 : 0;
}

void isp_core_no_extra(int on)
{
	no_extra = on ? 1 : 0;
}

/* Регистры, которые генератор таблиц НЕ извлёк.
 *
 * Найдены сверкой срезов: взяты только те, что у стока СТАБИЛЬНЫ в двух
 * независимых срезах (значит настройка, а не измерение) и при этом у нас
 * нулевые, то есть не задаются вовсе ни таблицей, ни геометрией.
 *
 * Проверка на стабильность здесь обязательна: соседние 0x1434 и 0x1438
 * выглядели точно так же — сток ненулевой, мы в нуле, — но между двумя
 * срезами стока они ПЛАВАЮТ (0x017b -> 0x0167), то есть измеряются
 * железом, и писать их бессмысленно.
 *
 * Значения сняты с живого стока на 1920x1080. Что они означают, не
 * разобрано: в Ispp_Init и Ispf_Init их нет, а по константам в стоковом
 * приложении они не находятся — видимо, вычисляются по ходу.
 *
 * 0x604..0x614 и 0x624..0x62c — сетка статистики DRC: первая для сбора, вторая
 * для применения (setStatWindowSize, 0x36290c). Срез был снят со стока без
 * заводского профиля и давал 9x16 окон по 8 ступеней; здесь то, что сток считает
 * по профилю для 1920x1080: 18x19 по 16, день и ночь одинаково. Буфер (0x644)
 * тот же, 76800 Б: старая сетка занимала в нём не больше 8 КиБ. */
static const struct isp_reg_init isp_extra_regs[] = {
	{ 0x02a4, 0x0000000f },
	{ 0x02cc, 0x00000001 },
	{ 0x02e0, 0x0000000f },
	{ 0x0604, 0x00101312 },
	{ 0x0608, 0x0069003b },
	{ 0x060c, 0x0000032f },
	{ 0x0610, 0x22691e21 },
	{ 0x0614, 0x00002e82 },
	{ 0x0624, 0x00101312 },
	{ 0x0628, 0x0069003b },
	{ 0x062c, 0x0000032f },
};

/* Окно пропуска: регистры со смещением в [skip_lo, skip_hi] не пишутся.
 * Нужно для половинного деления — когда известно, что пьедестал вносит
 * таблица целиком, а какой именно регистр, неизвестно. Перебирать их по
 * одному и долго, и рискованно, а так хватает нескольких прогонов. */
static uint32_t skip_lo, skip_hi;
static const char *skip_tab;	/* к какой таблице применять окно */

void isp_core_skip_range(uint32_t lo, uint32_t hi)
{
	skip_lo = lo;
	skip_hi = hi;
	/* Только Ispf: окно на Ispp не ставим, там настройка самого
	 * конвейера, и без неё тракт не стартует вовсе (проверено: 0
	 * кадров при пропуске любой из половин адресов). */
	skip_tab = "ispf_init_regs";
}

static size_t apply(const char *name, const struct isp_reg_init *tab, size_t n)
{
	size_t ok = 0, dead = 0, masked = 0, skipped = 0;
	uint32_t first_dead = 0;

	for (size_t i = 0; i < n; i++) {
		if (skip_hi && skip_tab && !strcmp(name, skip_tab) &&
		    tab[i].off >= skip_lo && tab[i].off <= skip_hi) {
			skipped++;
			continue;
		}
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
	if (skipped)
		printf(", %zu пропущено (0x%04x..0x%04x)", skipped, skip_lo, skip_hi);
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

/* Правка битов поверх текущего значения: сток местами не пишет регистр
 * целиком, а делает ldr -> orr/bic -> str. Таблицей такое не записать —
 * исходного значения мы не знаем, — поэтому повторяем саму операцию. */
static void apply_rmw(const char *name, const struct isp_reg_rmw *tab, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		uint32_t was = rd(tab[i].off);
		uint32_t now = (was & ~tab[i].clr) | tab[i].set;

		wr(tab[i].off, now);
		printf("isp: %s [0x%04x] 0x%08x -> 0x%08x (ставим 0x%08x)\n",
		       name, tab[i].off, was, rd(tab[i].off), tab[i].set);
	}
}

#define APPLY_RMW(tab) apply_rmw(#tab, (tab), sizeof(tab) / sizeof((tab)[0]))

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

	/* Окна статистики. Стоковый setStatWinSize (0x3646ac) считает их от
	 * геометрии: читает [0x138], берёт из него высоту (верхние 12 бит) и
	 * ширину (нижние 12), делит на размер окна и пакует частные по полям.
	 *
	 * Формулу я не восстановил. В функции две ветки по биту 5 поля +0x3cb
	 * структуры настроек, и обе дают не те числа, что стоят у стока:
	 * у него поля 14 и 24, а обе ветки дают их почти равными при любом
	 * размере окна. Остальные входы (+0x3c9, +0x3ce, +0x3cf) тоже из
	 * структуры, которой у нас нет.
	 *
	 * Поэтому значения сняты срезом с живого стока на 1920x1080 — то есть
	 * это РАБОЧИЕ числа для нашего разрешения, а не вычисленные. Для
	 * другого разрешения их придётся снимать заново или дочитать функцию.
	 * Без этой записи регистры остаются в послезагрузочном состоянии
	 * (0x000f1f1f — все поля в максимуме), чего сток не оставляет. */
	if (width == 1920 && height == 1080) {
		wr(REG_STATWIN_A0, 0x0006180eu);
		wr(REG_STATWIN_A1, 0x00510051u);
		wr(REG_STATWIN_A2, 0x000000cbu);
		wr(REG_STATWIN_A3, 0x231e231eu);
		wr(REG_STATWIN_A4, 0x00002682u);
		wr(REG_STATWIN_B0, 0x0006180eu);
		wr(REG_STATWIN_B1, 0x00510051u);
		wr(REG_STATWIN_B2, 0x000000cbu);
	} else {
		printf("isp: окна статистики для %ux%u неизвестны, "
		       "оставляю как есть\n", width, height);
	}

	/* Маска модулей обработки. Значение снято с живого стока: функция
	 * isp_common_set_ipb_module_cfg кладёт его из структуры настроек
	 * целиком, а саму структуру сток заполняет из своего конфига,
	 * которого у нас нет. От послезагрузочного отличается двумя битами:
	 * 0 стоит, 13 сброшен. */
	wr(REG_IPB_MODULES, IPB_MODULES_STOCK);

	/* Бит 3 регистра 0x590: сток берёт его из бита 1 байта +0xc34
	 * структуры настроек (setSideBoundaryAndSatParam, 0x362b34:
	 * ubfx ip,r3,#1,#1 -> bic #8 -> orr ip,lsl #3), и делает это
	 * КАЖДЫЙ КАДР из drc_ctrl_run — это рантаймовый регулятор, а не
	 * однократная настройка.
	 *
	 * У РАБОТАЮЩЕГО стока бит СТОИТ: два независимых среза дают
	 * 0x0590 = 0x0000000a (биты 1 и 3). Прежде здесь стояло снятие
	 * бита — вывод был сделан по послезагрузочному состоянию регистра,
	 * когда сток ещё не запущен, и это была ошибка.
	 *
	 * Регистр четырёхбитный, и бит 0 железо не удерживает: запись 0x0d
	 * из таблицы читается назад как 0x0c, запись 0xff — как 0x0e.
	 * Поэтому значение задаём битовой правкой, а не записью целиком. */
	wr(REG_SIDE_SAT, rd(REG_SIDE_SAT) | 8u);

	/* Баланс белого: у нас красный и синий были ПЕРЕСТАВЛЕНЫ местами.
	 *
	 * Стоковый isp_core_set_wb_init_cfg (0x354d1c) получает три
	 * коэффициента (R, G, B) и раскладывает их по ЧЕТЫРЁМ позициям по
	 * таблице байеровского шаблона, индекс которой берёт из битов 3..4
	 * регистра 0x28 (`ubfx lr, lr, #3, #2`). Зелёный кладётся дважды:
	 *     0x570 = поз0 | поз1 << 16
	 *     0x574 = поз2 | поз3 << 16
	 *
	 * Шаблон у нас и у стока одинаков (0x28 = 0x0008db94, индекс 2), а
	 * вот значения зеркальны:
	 *
	 *     сток: [0x35c, 0x200, 0x200, 0x2e4]  R=860 G=512 B=740
	 *     было: [0x2e4, 0x200, 0x200, 0x35c]  R=740 G=512 B=860
	 *
	 * Зелёный 0x200 = 512 = 1.0x у обоих — это опорный канал. А R и B
	 * поменяны местами: таблица регистров снята с .rodata образа, где
	 * коэффициенты лежат в СВОЁМ порядке, и генератор взял их как есть,
	 * не применив раскладку по шаблону.
	 *
	 * Сами величины с тех пор подняты в 1.215 раза против стоковых
	 * начальных: после вычитания чёрного (см. isp_apply_picture) прежние
	 * давали зелень на светлом. Подобрано по серой стене при одной лампе:
	 * U/V = 128/128 на всех яркостях. Поз0 (младшее слово 0x570) —
	 * красный, поз3 — синий. Для другого света нужен автоматический
	 * баланс, его пока нет. */
	wr(REG_WB_GAIN_LO, 0x02000415u);
	wr(REG_WB_GAIN_HI, 0x03830200u);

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

	/* Сброс ядра до заливки таблиц — сток зовёт isp_core_system_reset
	 * сразу после отображения регистров и до isp_startup. Без него
	 * [0xf0] и [0xf4] остаются в послезагрузочном состоянии: биты
	 * 4..5 и 0..1 отличаются от рабочих. */
	{
		uint32_t v = rd(REG_SYS_RESET_A);
		wr(REG_SYS_RESET_A, (v & ~0x30u) | 0x10u);
		v = rd(REG_SYS_RESET_B);
		wr(REG_SYS_RESET_B, (v & ~0x03u) | 0x02u);
	}

	/* Порядок — стоковый: сперва Ispp (постобработка), затем Ispf (фронт),
	 * затем кривые, затем геометрия, и только потом пуск конвейера.
	 * Менять его нельзя: Ispf_Init переписывает часть регистров 0x28/0x2c,
	 * которые Ispp_Init уже трогал. */
	size_t ok = 0, total = 0;
	/* Ключи --no-ispp / --no-ispf: половинное деление при поиске того,
	 * какая таблица вносит постоянную составляющую в яркость кадра.
	 * Без них остаётся только перебирать регистры по одному, а это и
	 * долго, и опасно. */
	if (!no_ispp) {
		ok += APPLY(ispp_init_regs);
		total += sizeof(ispp_init_regs) / sizeof(ispp_init_regs[0]);
	} else {
		puts("isp: таблицу Ispp НЕ применяю (--no-ispp)");
	}
	if (!no_ispf) {
		ok += APPLY(ispf_init_regs);
		total += sizeof(ispf_init_regs) / sizeof(ispf_init_regs[0]);
		APPLY_RMW(ispf_init_regs_rmw);
	} else {
		puts("isp: таблицу Ispf НЕ применяю (--no-ispf)");
	}
	/* Гамма-кривая (0x690..0x890, 129 записей). У ЖИВОГО СТОКА весь
	 * этот блок нулевой — проверено срезом регистров, снятым при
	 * работающем ipcam в тех же условиях. Таблица взята из Ispp_Init,
	 * то есть сток её пишет при инициализации, но потом обнуляет или
	 * не применяет. Ключ --no-gamma отключает её для проверки. */
	if (!no_gamma) {
		ok += APPLY(isp_gamma_regs);
		total += sizeof(isp_gamma_regs) / sizeof(isp_gamma_regs[0]);
	} else {
		puts("isp: гамма-кривую НЕ применяю (--no-gamma)");
	}
	ok += APPLY(isp_ltm_regs);
	total += sizeof(isp_ltm_regs) / sizeof(isp_ltm_regs[0]);
	/* Третья кривая, 0x0b4c..0x0c28. Генератор её не извлекал: эмулятор
	 * Ispp_Init/Ispf_Init этот блок не заполняет, и 56 регистров
	 * оставались нулями, тогда как у живого стока они заданы. Найдено
	 * сверкой срезов. Ключ --no-curve3 отключает её для проверки. */
	if (!no_curve3) {
		ok += APPLY(isp_curve3_regs);
		total += sizeof(isp_curve3_regs) / sizeof(isp_curve3_regs[0]);
	} else {
		puts("isp: третью кривую НЕ применяю (--no-curve3)");
	}
	/* Недостающие регистры — после основных таблиц, до геометрии:
	 * геометрия часть из них может переписать, и так же поступает сток. */
	if (!no_extra) {
		ok += APPLY(isp_extra_regs);
		total += sizeof(isp_extra_regs) / sizeof(isp_extra_regs[0]);
	} else {
		puts("isp: недостающие регистры НЕ применяю (--no-extra-regs)");
	}

	if (isp_set_geometry(width, height) < 0)
		return -1;

	printf("isp: принято %zu из %zu регистров, кадр %ux%u\n",
	       ok, total, width, height);
	return 0;
}

/* Матрица цветокоррекции, 512 = 1.0; строки — R, G, B на выходе. Регистры
 * 0x0a30..0x0a40 держат её по строкам, по два знаковых 13-битных числа
 * (isp_core_set_ccm_cfg, 0x360424).
 *
 * В стоковой таблице она единичная, то есть на картинку шли сырые цвета
 * сенсора. Подобрана 2026-12-26 на живом потоке по фото тех же предметов
 * (стакан красный с сине-зелёным, жёлтая ручка, бежевая стена) под тёплой
 * лампой и вместе с насыщенностью REG_SAT: порознь их менять нельзя. Сумма
 * каждой строки 512, поэтому серое остаётся серым при любом балансе. */
#define REG_CCM 0xa30u
static const int ccm[10] = {
	1000, -500,   12,
	-280,  930, -138,
	  25, -250,  737,
	0	/* десятое поле — первый из трёх сдвигов, не нужен */
};

static void apply_ccm(void)
{
	unsigned i;

	for (i = 0; i < 10; i += 2)
		wr(REG_CCM + i * 2, ((uint32_t)ccm[i] & 0x1fffu) |
		   ((uint32_t)ccm[i + 1] & 0x1fffu) << 16);
}

/* Матрица RGB -> YUV, 1024 = 1.0, полный диапазон. В стоковой таблице стоят
 * коэффициенты BT.601 (306/601/116), а кодер пишет в SPS BT.709 (ffprobe:
 * color_space=bt709), и плеер раскодировал бы цвета со сдвигом. Приводим к
 * BT.709. Поля идут подряд: Y(R,G,B), U(R,G,B), V(R,G,B), по два в регистре. */
#define REG_RGB2YUV 0xa60u
static const int rgb2yuv[10] = {
	 218,  732,   74,
	-117, -395,  512,
	 512, -465,  -47,
	0
};

/* Усиления строк U и V, 64 = 1.0. Сток (cie_ctrl) каждый кадр пересчитывает эти
 * две строки из байтов 0x4e2/0x4e3 профиля — так в нём заданы раздельные
 * усиления синей и красной цветности. Коэффициенты у него BT.601; у нас
 * остаются BT.709, масштаб тот же. */
static unsigned chroma_u = 64, chroma_v = 64;

static void apply_rgb2yuv(void)
{
	int m[10];
	unsigned i;

	for (i = 0; i < 10; i++) {
		unsigned k = i >= 3 && i < 6 ? chroma_u : i >= 6 && i < 9 ? chroma_v : 64;

		m[i] = rgb2yuv[i] * (int)k / 64;
	}
	for (i = 0; i < 10; i += 2)
		wr(REG_RGB2YUV + i * 2, ((uint32_t)m[i] & 0xfffu) |
		   ((uint32_t)m[i + 1] & 0xfffu) << 16);
}

void isp_core_chroma_gain(unsigned u, unsigned v)
{
	chroma_u = u;
	chroma_v = v;
	if (core.regs)
		apply_rgb2yuv();
}

/* Насыщенность: младшие биты — усиление U и V (256 = 1.0), старшее полуслово —
 * потолок их отклонения от 128. Проверено на живом потоке: 0x80 даёт вдвое
 * меньше цвета, чем 0x11c, а потолок 0xcc из таблицы срезал V красного на 41.
 * Усиление больше единицы нужно потому, что YGAMMA поднимает яркость примерно
 * вдвое, а цветность не трогает, и без него цвета блёклые. */
#define REG_SAT 0xe08u
#define SAT_CV2003 0x03ff0180u

/* Шумоподавление по усилению сенсора (U.6, 64 = 1.0x).
 *
 * Таблицы Ispp_Init/Ispf_Init задают его очень сильным, и сток потом каждый кадр ослабляет его по усилению
 * (ynr_ctrl_run, nr2d_ctrl_run, nr3d_ctrl_run). Этих регуляторов у нас нет, и стартовые значения стирали
 * фактуру: кадр выглядел акварелью. Замер на живом потоке, обходом по одному: сильнее всех мылит YNR, но
 * детали возвращаются, только если обойти все три. APC (резкость) при этом нужен.
 *
 * При большом усилении возвращается NR3D: он временной и портит детали меньше остальных. Порог выбран на
 * глаз, в темноте не проверен; зазор 4x/3x — чтобы режим не дёргался на границе. */
#define NR_GAIN_ON  (4u * 64)
#define NR_GAIN_OFF (3u * 64)

void isp_core_nr_by_gain(unsigned gain)
{
	static int nr3d = -1;		/* -1 — ещё не ставили */
	int want = gain >= NR_GAIN_ON ? 1 : gain < NR_GAIN_OFF ? 0 : nr3d > 0;
	uint32_t v;

	if (!core.regs || want == nr3d)
		return;
	nr3d = want;
	v = rd(REG_BYPASS_A) | BYPASS_A_NR2D | BYPASS_A_NR3D;
	wr(REG_BYPASS_A, want ? v & ~BYPASS_A_NR3D : v);
	wr(REG_BYPASS_B, rd(REG_BYPASS_B) | BYPASS_B_YNR);
	printf("isp: шумоподавление: NR3D %s, NR2D и YNR выключены (усиление %u.%02u)\n",
	       want ? "включён" : "выключен", gain / 64, gain % 64 * 100 / 64);
}

static void apply_mono(void)
{
	uint32_t v;

	if (!core.regs)		/* ещё не отображены: применит isp_core_start */
		return;
	v = rd(REG_CHROMA_MODE);
	wr(REG_CHROMA_MODE, mono ? v | CHROMA_MONO : v & ~CHROMA_MONO);
}

/* Шаблон при отражении кадра сенсором: {обычный, flip, mirror, оба}, таблица
 * стока 0x5b8ff8. В стоковых регистрах стоит 2, потому что сток всегда
 * включает оба отражения. */
static const uint32_t bayer_by_flip[4] = { 0, 3, 1, 2 };
static uint32_t bayer;

void isp_core_flipmirror(unsigned bits)
{
	bayer = bayer_by_flip[bits & 3];
}

void isp_core_flipmirror_live(unsigned bits)
{
	isp_core_flipmirror(bits);
	wr(REG_BYPASS_A, (rd(REG_BYPASS_A) & ~BAYER_MASK) | bayer << 3);
}

int isp_core_blue_first(void)
{
	return bayer == 2;
}

/* Уровень чёрного, цвет и DRC. Отступает от стоковых таблиц намеренно: с ними
 * кадр белёсый и чёрно-белый. Проверено на живом потоке 2026-12-26.
 *
 * Чёрный: cv2003 отдаёт тени с подставкой. Без вычитания её умножает баланс
 * белого (фиолетовые тени) и вытягивают DRC с гаммами (белёсый кадр).
 * 0x30 опускает чёрный с 15 до 1; при 0x40 тени уже срезаются в ноль.
 *
 * Таблица isp_regs_stock.h генерируемая, поэтому правки здесь, а не в ней. */
static void isp_apply_picture(void)
{
	uint32_t v;

	wr(REG_BLC_A, BLC_CV2003);
	wr(REG_BLC_B, BLC_CV2003);

	apply_ccm();
	apply_rgb2yuv();
	wr(REG_SAT, SAT_CV2003);

	apply_mono();

	/* Шаблон обязан отвечать отражению, иначе красный и синий меняются
	 * местами (0 и 2) или путаются с зелёным (1 и 3). */
	v = (rd(REG_BYPASS_A) & ~BAYER_MASK) | bayer << 3;
	wr(REG_BYPASS_A, use_drc ? v & ~BYPASS_A_DRC : v | BYPASS_A_DRC);

	printf("isp: чёрный 0x%08x/0x%08x, баланс 0x%08x/0x%08x, %s, "
	       "шаблон %u, DRC %s\n",
	       rd(REG_BLC_A), rd(REG_BLC_B),
	       rd(REG_WB_GAIN_LO), rd(REG_WB_GAIN_HI),
	       rd(REG_CHROMA_MODE) & CHROMA_MONO ? "ч/б" : "цвет",
	       (rd(REG_BYPASS_A) & BAYER_MASK) >> 3,
	       rd(REG_BYPASS_A) & BYPASS_A_DRC ? "выключен" : "включён");
}

int isp_core_start(void)
{
	if (!core.regs)
		return -1;

	/* После ISP_IOC_ARM_VI: он переписывает часть регистров. */
	isp_apply_picture();

	/* Стоковый Isp_PkgEnable, слово в слово:
	 *   [0x100] = 4 ; [0x34] = 5 ; [0x100] |= 1 */
	wr(REG_PKG_CTRL, 4);
	wr(REG_PKG_MODE, 5);
	/* Маску модулей ОБЯЗАТЕЛЬНО переставить здесь, непосредственно перед
	 * пуском. Она задаётся в isp_core_init, но ioctl ISP_IOC_ARM_VI
	 * (isp_sensor_arm) её затирает: драйвер при постановке VI на поток
	 * перезаписывает регистр 0x30 своим значением.
	 *
	 * Измерено печатью по шагам: после isp_core_init и вплоть до вызова
	 * isp_sensor_arm в регистре стоит записанное 0x00fedf83, а сразу
	 * после — 0x0096df83, то есть сброшены биты 19, 21 и 22. */
	wr(REG_IPB_MODULES, IPB_MODULES_STOCK);
	printf("isp: маска модулей перед пуском 0x%08x (хотели 0x%08x)\n",
	       rd(REG_IPB_MODULES), IPB_MODULES_STOCK);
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

/* Рабочий цикл ISP. Сток дёргает его из своего потока через API_ISP_Run
 * (0x34a8fc -> isp_core_run 0x35fbf0). Нам нужны три команды из него:
 *
 *   0x80786905 — забрать статистику, 120 Б (stat_update 0x3585b0).
 *                В драйвере эта ветка (isp_ioctl 0x510c) вызывает
 *                triBuf_switch_out для ДВУХ колец: +0xb8 и +0xe0.
 *                Больше switch_out не зовёт никто, то есть без этой
 *                команды кольца не проворачиваются.
 *   0x40016911 — пометить статистику обработанной, 1 байт = 1
 *                (isp_core_set_stat_ready 0x3545e4).
 *   0x40046909 — счётчики для надзора за остановкой конвейера
 *                (handle_no_pic_end 0x355be8). */
#define ISP_IOC_GET_STAT   0x80786905u
#define ISP_IOC_STAT_READY 0x40016911u
#define ISP_IOC_GET_CNT    0x40046909u

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

/* Размеры кусков считает isp_core_get_buf_size (сток 0x352ed8); для
 * 1920x1080 эмуляция дала эти значения, и они совпали с эталоном:
 * сумма с выравниванием укладывается в 3016 КиБ блока "isp". */
static uint32_t buf_size_stat(uint32_t w, uint32_t h)
{
	uint32_t line = ((w / 4u) * 10u + 7u) >> 3;
	line = (line + 7u) & ~7u;
	return (h / 4u) * line;		/* 162 000 при 1920x1080 */
}

int isp_core_alloc_bufs(int ispfd, unsigned frames)
{
	uint32_t pool[3] = { 0, 0, 0 };
	uint8_t addrs[120];	/* 0x40786904 — поля для обработчика прерывания */
	uint8_t bufs[88];	/* 0x40016920 — раскладка по регистрам ISP */
	uint32_t pa_frame, pa_r2f4, pa_r304, pa_r314, pa_r644;
	uint32_t pa_pkg, pa_r4ec, pa_r524, pa_r2dc;
	uint32_t sz_stat;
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

	sz_stat = buf_size_stat(core.width ? core.width : 1920u,
				core.height ? core.height : 1080u);

	/* Раскладка пула снята с ЖИВОГО стока (срез регистров ispdump при
	 * работающем ipcam, база пула 0xa2f20000) — гадать больше не нужно:
	 *
	 *   +0x000000    512 Б  -> регистр 0xf8, таблица с палитрами GOSD
	 *   +0x000200  8 240 Б  -> регистр 0x524
	 *   +0x002230 66 256 Б  -> 0x4ec   (статистика)
	 *   +0x012500 20 480 Б  -> 0x2f4
	 *   +0x017500  2 591 872 -> 0x2e4, 0x2ec, 0x2a0   КАДР
	 *   +0x290180    128 Б  -> 0x2dc
	 *   +0x290200 162 048 Б -> 0x304, 0x30c
	 *   +0x2b7b00 162 048 Б -> 0x314, 0x31c, 0x418
	 *   +0x2df400 76 800 Б  -> 0x644, 0x654
	 *
	 * Прежняя моя раскладка была задом наперёд: кадр я клал первым
	 * куском и отдавал его регистру 0x304, где у стока статистика, а
	 * 0x2e4 получал начало пула. Отсюда и Detect frame size 6348x0.
	 *
	 * Смещения держим стоковые: они выверены железом, а их сумма точно
	 * укладывается в блок 3016 КиБ. */
	{
		const uint32_t b = pool[0];

		pa_pkg  = b;
		pa_r524 = b + 0x000200u;
		pa_r4ec = b + 0x002230u;
		pa_r2f4 = b + 0x012500u;
		pa_frame = b + 0x017500u;	/* 0x2e4, 0x2ec, 0x2a0 */
		pa_r2dc = b + 0x290180u;
		pa_r304 = b + 0x290200u;
		pa_r314 = b + 0x2b7b00u;
		pa_r644 = b + 0x2df400u;
	}

	printf("isp: раскладка пула: кадр 0x%08x, статистика 0x%08x,"
	       " 0x304 0x%08x, 0x314 0x%08x\n",
	       pa_frame, pa_r4ec, pa_r304, pa_r314);

	/* Первая команда: поля для обработчика прерывания (ispf_get_stat
	 * читает +0xdc). Смещения — из раскладки двумя блоками по 40 байт. */
	memset(addrs, 0, sizeof addrs);
	/* +0xb0 — не буфер кадров, а буфер ЗАПИСЕЙ статистики: и
	 * ispp_get_stat (0x1304), и ispp_set_stat_addr (0x115c) считают шаг
	 * равным 0x60c8 на кадр, а полный кадр занимает 2 592 000 Б. Значит
	 * сюда идёт кусок статистики, размером frames * 0x60c8. */
	/* +0xb0 — база, от которой ispp_set_stat_addr считает адреса для
	 * регистров 0x4ec и 0x524 (прибавляя 0x2030 и 0x200 соответственно).
	 * У стока это самое начало пула + 0x200, что и даёт в регистрах
	 * 0x524 = база+0x200 и 0x4ec = база+0x2230. Сверено срезом. */
	memcpy(&addrs[0x04], &pa_r524, 4);	/* -> +0xb0 */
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
	 *   0x3c -> 0xf8 и ioremap 512 Б -> +0xa4, затем ispp_set_stat_addr
	 *
	 * По 0x3c — таблица, которую железо само читает каждый кадр: заголовок
	 * 0x4000041c (64 слова с адреса 0x41c * 4 = 0x1070 в VPU) и палитры
	 * четырёх слоёв GOSD. Раньше сюда шёл адрес буфера статистики 0x524,
	 * и железо затирало палитру: слои с индексным цветом были невидимы. */
	memset(bufs, 0, sizeof bufs);
	memcpy(&bufs[0x18], &pa_frame, 4);	/* -> 0x2ec  кадр */
	memcpy(&bufs[0x1c], &pa_r304,  4);	/* -> 0x304, 0x30c */
	memcpy(&bufs[0x20], &pa_r314,  4);	/* -> 0x314, 0x31c, 0x418 */
	memcpy(&bufs[0x24], &pa_r2f4,  4);	/* -> 0x2f4, 0x2fc */
	memcpy(&bufs[0x28], &pa_r644,  4);	/* -> 0x644, 0x654 */
	memcpy(&bufs[0x34], &pa_frame, 4);	/* -> 0x2e4  тот же кадр */
	memcpy(&bufs[0x3c], &pa_pkg,   4);	/* -> 0xf8, ioremap 512 Б -> +0xa4 */

	if (ioctl(ispfd, ISP_IOC_SET_BUFS, bufs) != 0) {
		fprintf(stderr, "isp: ioctl 0x%08x (регистры): %s\n",
			ISP_IOC_SET_BUFS, strerror(errno));
		return -1;
	}

	printf("isp: буферы разложены по регистрам (%u кадров)\n", frames);
	return 0;
}

/* Один оборот рабочего цикла ISP: забрать статистику и отпустить её.
 *
 * ПОПРАВКА по итогам разбора: прежнее утверждение, будто без этого
 * «кольца не проворачиваются и конвейер встаёт», НЕВЕРНО. Во-первых,
 * triBuf обслуживает буферы СТАТИСТИКИ, а не кадров изображения.
 * Во-вторых, запуск с --no-run (ни одного оборота) дал 664 начатых
 * кадра и ровно те же 2 завершения, что и с рабочим циклом, — значит
 * на прохождение кадров этот цикл не влияет вовсе.
 *
 * Возвращает 0, если статистика
 * забрана, -1 при ошибке команды. */
int isp_core_run_once(int ispfd)
{
	unsigned char stat[120];
	unsigned char ready = 1;
	int r;

	memset(stat, 0, sizeof stat);
	errno = 0;
	r = ioctl(ispfd, ISP_IOC_GET_STAT, stat);
	if (r != 0) {
		fprintf(stderr, "isp: ioctl 0x%08x (статистика): вернул %d (0x%08x), errno %d (%s)\n",
			ISP_IOC_GET_STAT, r, (unsigned)r, errno,
			errno ? strerror(errno) : "не выставлен");
		return -1;
	}

	errno = 0;
	r = ioctl(ispfd, ISP_IOC_STAT_READY, &ready);
	if (r != 0) {
		fprintf(stderr, "isp: ioctl 0x%08x (статистика обработана): вернул %d (0x%08x), errno %d (%s)\n",
			ISP_IOC_STAT_READY, r, (unsigned)r, errno,
			errno ? strerror(errno) : "не выставлен");
		return -1;
	}
	return 0;
}
