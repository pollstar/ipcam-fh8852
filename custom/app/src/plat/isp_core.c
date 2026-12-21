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

	core.width = width;
	core.height = height;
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
