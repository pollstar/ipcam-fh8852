/*
 * isp_iq.c — заводской профиль картинки сенсора: гамма и DRC.
 *
 * Сток держит настройку изображения не в коде, а в файле
 * sensor/<сенсор>_attr.hex (ещё _night_ и _whitelight_). Это блок параметров
 * isp_core целиком, 0x1378 байт, под XOR с ключом в 16 байт. API_ISP_LoadIspParam
 * копирует его в блок, и регуляторы *_ctrl_run каждый кадр считают из него
 * регистры под текущее усиление. Таблицы isp_regs_stock.h — встроенные значения
 * Ispp_Init/Ispf_Init, профиля в них нет: с ними обе гаммы сильные и идут подряд
 * (0.125 -> 0.42 дважды), отчего кадр белёсый.
 *
 * Здесь повторены два регулятора стока, по декомпиляции (doc/disasm/c):
 *
 *   gamma_ctrl_run + get_gamma   кривые уходят драйверу командой 0x40046924,
 *                                он заливает их в прерывании кадра и сам ставит
 *                                биты обхода 2 и 8 регистра 0x2c
 *   drc_ctrl_run + getDrcCurve   регистры 0x594..0x600 по усилению, кривая —
 *                                командой 0x40016923 (129 слов в 0x690)
 *
 * и два регулятора цвета:
 *
 *   ccm_ctrl_run                 матрица цветокоррекции (0xa30..0xa44): в профиле
 *                                их четыре, под разный свет, сток смешивает две
 *                                соседние по положению, найденному автобалансом
 *   yc_ctrl_run                  насыщенность, её потолок и контраст по усилению
 *                                (0xe00, 0xe08), усиления U и V
 *
 * Не повторён setStatWindowSize (окна статистики DRC, 0x604..0x62c): там стоят
 * значения, снятые с живого стока (isp_extra_regs в isp_core.c). Они отличаются
 * от тех, что дал бы профиль (сетка 9x16 вместо 29x51), но согласованы между
 * собой.
 *
 * Смещения полей — в блоке параметров; их имена в SDK неизвестны, поэтому
 * названы по регулятору и смыслу.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>

#include "isp_core.h"
#include "isp_iq.h"
#include "isp_nr_stock.h"

#define IQ_SIZE 0x1378u

static const uint8_t iq_key[16] = {
	0xa8, 0xfd, 0x6a, 0x31, 0x12, 0xa9, 0xe5, 0x19,
	0xd5, 0xb6, 0x94, 0x1a, 0x10, 0x8a, 0xe9, 0xf1,
};

/* Биты включения модулей, байт 0x11 блока. */
#define IQ_EN_B		0x11u
#define IQ_EN_CCM	0x02u
#define IQ_EN_YIE	0x08u
#define IQ_EN_CIE	0x10u
#define IQ_EN_GAMMA	0x40u
#define IQ_EN_DRC	0x80u

/* Гамма. */
#define IQ_GAMMA_MODE	0x591u	/* биты 0..1 режим, 2..3 выбор Y, 4..5 выбор C */
#define IQ_GAMMA_Y_USER	0x59cu	/* 160 x u16, 10 бит */
#define IQ_GAMMA_C_USER	0x6dcu
#define IQ_GAMMA_Y_CUR	0x81cu	/* кривые, с которыми профиль был снят */
#define IQ_GAMMA_C_CUR	0x95cu
#define GAMMA_BYTES	0x140u
#define GAMMA_SEL_USER	3u
#define REG_GAMMA_MODE	0xa78u
#define GAMMA_MODE_BIT	0x10u

/* Цвет. Матрица — 24 байта: девять знаковых 13-битных коэффициентов (512 = 1.0)
 * и три сдвига, по два в слове, как в регистрах. Белая точка — R/G и B/G серого
 * под тем светом, для которого матрица снята, 4096 = 1.0; идут от холодного
 * света к тёплому. Наши замеры серой стены (isp_awb.c: 0.49/0.57 и 0.70/0.46)
 * ложатся между второй и третьей. */
#define IQ_CCM		0x238u
#define CCM_BYTES	24u
#define CCM_COUNT	4u
#define IQ_WP		0x210u	/* 4 x (u16 R/G, u16 B/G) */
#define REG_CCM		0xa30u

#define IQ_YIE_FLAGS	0x4c0u	/* бит 0 контраст по усилению, бит 2 яркость */
#define IQ_CIE_FLAGS	0x4e0u	/* бит 0 насыщенность по усилению, выше — поворот тона */
#define IQ_CIE_MODE	0x4e4u	/* бит 0 таблица цветности, 2 порог, 3 потолок по усилению */
#define REG_YIE		0xe00u
#define REG_SAT		0xe08u
#define REG_CHROMA	0xe0cu
#define REG_CIE_THR	0xeb0u

/* DRC. */
#define IQ_DRC_FLAGS	0xc34u
#define DRC_BY_GAIN	0x01u	/* таблицы по усилению вместо одиночных значений */
#define DRC_SIDE	0x02u
#define DRC_USER_CURVE	0x04u
#define DRC_ENABLE	0x80u
#define IQ_DRC_CURVE	0xcd0u
#define DRC_CURVE_BYTES	0x204u

#define ISP_IOC_DRC_CURVE 0x40016923u
#define ISP_IOC_GAMMA	  0x40046924u

/* Что ждёт драйвер (isp_ioctl: copy_from_user 0x28c и 0x208). Последнее слово —
 * признак «есть новое»: прерывание кадра видит его, заливает и сбрасывает. */
struct drv_gamma {
	uint8_t  y[GAMMA_BYTES];
	uint8_t  c[GAMMA_BYTES];
	uint32_t y_on;		/* 0 -> драйвер ставит обход YGAMMA (0x2c бит 8) */
	uint32_t c_on;		/* 0 -> обход CGAMMA (0x2c бит 2) */
	uint32_t update;
};

struct drv_drc {
	uint8_t  curve[DRC_CURVE_BYTES];
	uint32_t update;
};

/* Два профиля: дневной и ночной (под ИК). iq смотрит на действующий; все регуляторы читают через него.
 * Ночной необязателен: без него ночью остаётся дневная настройка. */
static uint8_t iq_buf[2][IQ_SIZE];
static int iq_have[2];
static const uint8_t *iq = iq_buf[0];
static int iq_night;		/* действует ночной */
static int iq_ok;		/* дневной загружен: профиль вообще в работе */

/* Память регуляторов «что уже записано». Сбрасывается при смене профиля, чтобы всё встало заново. */
static struct {
	unsigned ccm_idx, ccm_pos;
	int nr_g, nr_t;
	unsigned gain;
} done = { ~0u, 0, -1, -1, 0 };

static unsigned u16at(unsigned off)
{
	return iq[off] | iq[off + 1] << 8;
}

int isp_iq_load(const char *path, int night)
{
	uint8_t buf[IQ_SIZE];
	FILE *f = fopen(path, "rb");
	size_t n, i;

	night = !!night;
	iq_have[night] = 0;
	if (!night)
		iq_ok = 0;
	if (!f) {
		fprintf(stderr, "iq: %s: %s\n", path, strerror(errno));
		return -1;
	}
	n = fread(buf, 1, sizeof buf, f);
	fclose(f);
	if (n != sizeof buf) {
		fprintf(stderr, "iq: %s: %zu байт вместо %u\n", path, n, IQ_SIZE);
		return -1;
	}
	for (i = 0; i < sizeof buf; i++)
		buf[i] ^= iq_key[i % sizeof iq_key];
	/* Та же проверка, что в API_ISP_LoadIspParam: старшее полуслово версии. */
	if (buf[2] != 1 || buf[3] != 0) {
		fprintf(stderr, "iq: %s: не профиль (версия %02x%02x)\n", path, buf[3], buf[2]);
		return -1;
	}
	memcpy(iq_buf[night], buf, IQ_SIZE);
	iq_have[night] = 1;
	if (!night) {
		iq_ok = 1;
		isp_core_drc((buf[IQ_EN_B] & IQ_EN_DRC) && (buf[IQ_DRC_FLAGS] & DRC_ENABLE));
	}
	printf("iq: %s профиль %s\n", night ? "ночной" : "дневной", path);
	return 0;
}

int isp_iq_loaded(void)
{
	return iq_ok;
}

/* Цель автоэкспозиции в единицах нашего замера (isp_ae.c: линейное среднее сетки,
 * 10 бит).
 *
 * У стока опорная яркость — байт 0x38 (getStaticLumaRef), шкала 0..255, а замер
 * ae_metering — корень: isqrt(X << 12) >> 4, где X — 12-битная линейная яркость.
 * Отсюда X = ref^2 / 16, в наших 10 битах — ref^2 / 64: для дневных 94 выходит
 * 138. Прежняя цель 40 подбиралась под встроенные гаммы, поднимавшие сигнал
 * дважды; с гаммой профиля кадр на ней тёмный (медиана 48 из 255). */
unsigned isp_iq_ae_target(void)
{
	unsigned ref = iq[0x38];

	return iq_ok && ref ? ref * ref / 64 : 0;
}

/* Стоковые interpolate (0x3582f0) и gainMapping (0x358418) для байтовых таблиц:
 * 12 значений на усиления 1x, 2x .. 2048x (U.6), между соседними — прямая. */
static unsigned by_gain(unsigned tab, unsigned gain)
{
	unsigned li = 0, g;
	int y0, y1, slope, r;

	if (gain < 64)
		gain = 64;
	for (g = gain; g >>= 1;)
		li++;
	if (li >= 6 + 11)
		return iq[tab + 11];
	y0 = iq[tab + li - 6];
	y1 = iq[tab + li - 5];
	slope = ((y1 - y0) << 16) / (1 << li);
	r = slope * (int)(gain - (1u << li)) + (slope >= 0 ? 0x8000 : -0x8000);
	if (r < 0)
		r += 0xffff;
	return (unsigned)(y0 + (r >> 16));
}

static void rmw(uint32_t off, uint32_t mask, uint32_t val)
{
	isp_core_write(off, (isp_core_read(off) & ~mask) | (val & mask));
}

/* drc_ctrl_run без окон статистики. */
static void drc_by_gain(unsigned gain)
{
	int tab = iq[IQ_DRC_FLAGS] & DRC_BY_GAIN;
	unsigned bright, strength, limit, a, b, c, d, side_lo, side_hi;
	unsigned lo, hi, n, step, half;

	/* setBrightParam */
	bright = tab ? by_gain(0xc70, gain) : iq[0xc4e];
	rmw(0x5ac, 0xff, 0xff - bright);
	isp_core_write(0x5a4, u16at(0xc48) & 0x1fff);
	isp_core_write(0x5fc, (u16at(0xc5c) & 0xfff) | (uint32_t)iq[0xc5e] << 16);

	/* setContrastParam */
	if (tab) {
		strength = by_gain(0xc64, gain);
		limit = by_gain(0xc7c, gain);
		a = by_gain(0xc88, gain) & 0xff;
		b = by_gain(0xc94, gain) & 0xff;
		c = by_gain(0xca0, gain) & 0xff;
		d = by_gain(0xcac, gain) & 0xff;
	} else {
		strength = iq[0xc4a] & 0x7f;
		limit = iq[0xc4c];
		a = iq[0xc50];
		b = iq[0xc51];
		c = iq[0xc52];
		d = iq[0xc53];
	}
	if (strength > 0x7f)
		strength = 0x7f;
	isp_core_write(0x5f0, a | b << 8 | c << 16 | d << 24);
	isp_core_write(0x5f4, iq[0xc54] | iq[0xc55] << 8 | iq[0xc56] << 16 |
		       (uint32_t)(iq[0xc57] & 7) << 24);
	isp_core_write(0x5f8, iq[0xc58] | iq[0xc59] << 8 | iq[0xc5a] << 16 |
		       (uint32_t)(iq[0xc5b] & 7) << 24);
	rmw(0x5a8, 0x7f0000, (0x7f - strength) << 16);
	isp_core_write(0x5ec, limit);

	/* setGradCoordinate */
	hi = u16at(0xc3e) & 0x1fff;
	if (hi > 0xfff)
		hi = 0xfff;
	lo = u16at(0xc3c) & 0x1fff;
	if (lo > hi)
		lo = hi;
	n = iq[0xc40];
	step = (hi - lo) / (n ? n : 1);
	half = step >> 1;
	isp_core_write(0x594, n | n << 8 | n << 16);
	isp_core_write(0x598, half | step << 12);
	isp_core_write(0x59c, (hi - n * (step - half)) | hi << 12);
	isp_core_write(0x5a0, lo | hi << 13);

	/* setSideBoundaryAndSatParam */
	rmw(0x590, 8, iq[IQ_DRC_FLAGS] & DRC_SIDE ? 8 : 0);
	if (iq[IQ_DRC_FLAGS] & DRC_SIDE)
		rmw(0x664, 0x3fff, (0xffu - iq[0xc44]) * 0x40);
	side_lo = tab ? by_gain(0xcb8, gain) : iq[0xc60];
	side_hi = tab ? by_gain(0xcc4, gain) : iq[0xc62];
	isp_core_write(0x600, side_lo | side_hi << 16);
}

/* yc_ctrl_run: yie_ctrl и cie_ctrl. */
static void color_by_gain(unsigned gain)
{
	if (iq[IQ_EN_B] & IQ_EN_YIE) {
		unsigned contrast = iq[IQ_YIE_FLAGS] & 1 ? by_gain(0x4c8, gain) : iq[0x4c4];
		unsigned bright = iq[IQ_YIE_FLAGS] & 4 ? by_gain(0x4d4, gain) : iq[0x4c5];

		rmw(REG_YIE, 0x00ff03ff, (contrast & 0x3ff) | (bright & 0xff) << 16);
	}
	if (iq[IQ_EN_B] & IQ_EN_CIE) {
		unsigned sat = iq[IQ_CIE_FLAGS] & 1 ? by_gain(0x4ec, gain) : iq[0x4e1];
		unsigned top = iq[IQ_CIE_MODE] & 8 ? by_gain(0x4f8, gain) : iq[0x4e5];

		rmw(REG_SAT, 0x03fc03ff, (sat & 0xff) << 2 | (top & 0xff) << 18);
	}
}

/* Постоянная часть cie_ctrl. Бит 0 регистра 0xe0c (таблица цветности) не
 * трогаем: таблицы у нас нет, а сам бит занят под ч/б режим (isp_core_mono).
 * Поворот тона (старшие биты 0x4e0) в профилях cv2003 нулевой и не повторён. */
static void color_static(void)
{
	unsigned u = iq[0x4e2], v = iq[0x4e3];

	if (!(iq[IQ_EN_B] & IQ_EN_CIE))
		return;
	isp_core_chroma_gain(u > 200 ? 200 : u, v > 200 ? 200 : v);
	rmw(REG_CHROMA, 0x100, iq[IQ_CIE_MODE] & 4 ? 0x100 : 0);
	rmw(REG_CIE_THR, 0x1ff, u16at(0x4e8));
	if ((int8_t)iq[IQ_CIE_FLAGS] >> 1)
		fprintf(stderr, "iq: поворот тона %d из профиля не применён\n",
			(int8_t)iq[IQ_CIE_FLAGS] >> 1);
}

static int s13(unsigned v)
{
	return v & 0x1000 ? (int)(v & 0x1fff) - 0x2000 : (int)(v & 0x1fff);
}

/* ccm_ColorCorrection (0x361e7c): смесь двух матриц, вес правой pos из 256. */
static void ccm_mix(unsigned left, unsigned right, unsigned pos)
{
	unsigned i;

	for (i = 0; i < CCM_BYTES; i += 4) {
		uint32_t w = 0;
		unsigned h;

		for (h = 0; h < 4; h += 2) {
			int a = s13(u16at(IQ_CCM + left * CCM_BYTES + i + h));
			int b = s13(u16at(IQ_CCM + right * CCM_BYTES + i + h));
			int m = b * (int)pos + a * (int)(256 - pos) + 128;

			if (m < 0)
				m += 255;
			w |= ((uint32_t)(m >> 8) & 0x1fff) << (h * 8);
		}
		isp_core_write(REG_CCM + i, w);
	}
}

/* Место текущего света между белыми точками профиля.
 *
 * Сток ищет его своим автобалансом (calcCTPos) в собственных координатах; у нас
 * автобаланс свой, и от него есть только усиления. Но усиления — это обратные
 * R/G и B/G серого, а их отношение (R/G)/(B/G) = b_gain/r_gain растёт от
 * холодного света к тёплому монотонно: у точек cv2003 это 0.37, 0.79, 1.44,
 * 2.57. По нему и интерполируем. */
static void ccm_by_wb(unsigned r_gain, unsigned b_gain)
{
	unsigned q[CCM_COUNT], cur, i, pos;

	if (!(iq[IQ_EN_B] & IQ_EN_CCM) || !r_gain || !b_gain)
		return;
	for (i = 0; i < CCM_COUNT; i++) {
		unsigned rg = u16at(IQ_WP + i * 4), bg = u16at(IQ_WP + i * 4 + 2);

		if (!rg || !bg)
			return;
		q[i] = rg * 1024u / bg;
	}
	cur = b_gain * 1024u / r_gain;
	for (i = 0; i < CCM_COUNT - 2 && cur >= q[i + 1]; i++)
		;
	if (cur <= q[i])
		pos = 0;
	else if (cur >= q[i + 1] || q[i + 1] <= q[i])
		pos = 256;
	else
		pos = (cur - q[i]) * 256u / (q[i + 1] - q[i]);
	/* Мелкие сдвиги веса глазу не видны, а запись на ходу — лишний риск. */
	if (i == done.ccm_idx && pos + 8 > done.ccm_pos && pos < done.ccm_pos + 8)
		return;
	if (done.ccm_idx == ~0u)
		printf("iq: матрица цвета: между %u и %u, вес %u/256\n", i, i + 1, pos);
	done.ccm_idx = i;
	done.ccm_pos = pos;
	ccm_mix(i, i + 1, pos);
}

void isp_iq_by_wb(unsigned r_gain, unsigned b_gain)
{
	if (iq_ok)
		ccm_by_wb(r_gain, b_gain);
}

static int send_gamma(int ispfd)
{
	struct drv_gamma g;
	unsigned mode = iq[IQ_GAMMA_MODE] & 3;
	unsigned sel_y = iq[IQ_GAMMA_MODE] >> 2 & 3, sel_c = iq[IQ_GAMMA_MODE] >> 4 & 3;

	/* gamma_SetMode (0x363a54): 0 — обе выключены, 1 и 3 — обе включены,
	 * 2 — только цветовая. Бит регистра стоит во всех режимах, кроме 1. */
	if (mode)
		rmw(REG_GAMMA_MODE, GAMMA_MODE_BIT, mode == 1 ? 0 : GAMMA_MODE_BIT);
	/* Встроенных кривых стока (gamma_SetPreSetCurve) у нас нет; если профиль
	 * просит их, берём ту, с которой он был снят. */
	memcpy(g.y, iq + (sel_y == GAMMA_SEL_USER ? IQ_GAMMA_Y_USER : IQ_GAMMA_Y_CUR), GAMMA_BYTES);
	memcpy(g.c, iq + (sel_c == GAMMA_SEL_USER ? IQ_GAMMA_C_USER : IQ_GAMMA_C_CUR), GAMMA_BYTES);
	g.y_on = mode == 1 || mode == 3;
	g.c_on = mode != 0;
	g.update = 1;
	if (ioctl(ispfd, ISP_IOC_GAMMA, &g) != 0) {
		fprintf(stderr, "iq: ioctl 0x%08x (гамма): %s\n", ISP_IOC_GAMMA, strerror(errno));
		return -1;
	}
	printf("iq: гамма: режим %u, яркостная %s, цветовая %s\n", mode,
	       g.y_on ? "включена" : "в обход", g.c_on ? "включена" : "в обход");
	return 0;
}

static int send_drc_curve(int ispfd)
{
	struct drv_drc d;

	/* Без своей кривой сток берёт встроенную; она уже залита таблицей
	 * isp_gamma_regs (регистр 0x690), трогать нечего. */
	if (!(iq[IQ_DRC_FLAGS] & DRC_USER_CURVE))
		return 0;
	memcpy(d.curve, iq + IQ_DRC_CURVE, DRC_CURVE_BYTES);
	d.update = 1;
	if (ioctl(ispfd, ISP_IOC_DRC_CURVE, &d) != 0) {
		fprintf(stderr, "iq: ioctl 0x%08x (кривая DRC): %s\n", ISP_IOC_DRC_CURVE, strerror(errno));
		return -1;
	}
	return 0;
}

static int drc_on(void)
{
	return (iq[IQ_EN_B] & IQ_EN_DRC) && (iq[IQ_DRC_FLAGS] & DRC_ENABLE);
}

int isp_iq_start(int ispfd, unsigned gain)
{
	int rc = 0;

	if (!iq_ok)
		return -1;
	if (iq[IQ_EN_B] & IQ_EN_GAMMA)
		rc |= send_gamma(ispfd);
	color_static();
	color_by_gain(gain);
	if (drc_on()) {
		drc_by_gain(gain);
		rc |= send_drc_curve(ispfd);
		printf("iq: DRC включён, кривая %s\n",
		       iq[IQ_DRC_FLAGS] & DRC_USER_CURVE ? "из профиля" : "встроенная");
	}
	return rc;
}

/* Шумоподавление и резкость.
 *
 * У стока это пять регуляторов (apc, ynr, cnr, nr2d, nr3d) и несколько мелких (битые пиксели, баланс
 * зелёных, пурпурная кайма), около тысячи строк с таблицами в .rodata. Переносить их руками — верный
 * способ ошибиться в формуле и ловить ошибку на глаз, поэтому код стока исполнен в эмуляторе с заводским
 * профилем, а сюда попали готовые значения регистров по сетке режимов (isp_nr_stock.h). Между узлами
 * берётся ближайший: шаг сетки — полступени, соседние наборы отличаются мало.
 *
 * Обходы модулей снимаются здесь же: со встроенными стартовыми значениями NR2D, NR3D и YNR стирали
 * фактуру, и isp_core_nr_by_gain их выключал; с заводскими они работают как у стока. */
#define REG_BYPASS_A 0x028u
#define BYPASS_A_NR (1u << 16 | 1u << 17)		/* NR3D, NR2D */
#define REG_BYPASS_B 0x02cu
#define BYPASS_B_NR (1u << 3 | 1u << 4 | 1u << 5)	/* YNR, CNR, APC */

/* Ближайший узел сетки в логарифмической шкале: граница — среднее геометрическое соседей. */
static unsigned nearest(const uint16_t *grid, unsigned n, unsigned v)
{
	unsigned i;

	for (i = 0; i + 1 < n; i++)
		if (v * v < (unsigned)grid[i] * grid[i + 1])
			break;
	return i;
}

static void nr_apply(unsigned gain, unsigned intt)
{
	static int bypass_off;
	const struct nr_set *n = iq_night ? &nr_night : &nr_day;
	unsigned g = nearest(nr_gain_grid, NR_GAINS, gain);
	unsigned t = nearest(nr_intt_grid, NR_INTTS, intt);
	int first = done.nr_g < 0;
	unsigned i;

	if (first)
		for (i = 0; i < n->nfix; i++)
			rmw(n->fix[i].reg, n->fix[i].mask, n->fix[i].val);
	if ((int)g != done.nr_g)
		for (i = 0; i < n->ngreg; i++)
			rmw(n->greg[i].reg, n->greg[i].mask, n->gval[g * n->ngreg + i]);
	if ((int)g != done.nr_g || (int)t != done.nr_t)
		for (i = 0; i < n->nbreg; i++)
			rmw(n->breg[i].reg, n->breg[i].mask, n->bval[(t * NR_GAINS + g) * n->nbreg + i]);
	if (!bypass_off) {
		/* обходы — после значений, чтобы модуль не поработал кадр на старых */
		rmw(REG_BYPASS_A, BYPASS_A_NR, 0);
		rmw(REG_BYPASS_B, BYPASS_B_NR, 0);
		bypass_off = 1;
	}
	if (first)
		printf("iq: шумоподавление и резкость: %s таблица (NR2D, NR3D, YNR, CNR, APC)\n",
		       iq_night ? "ночная" : "дневная");
	done.nr_g = g;
	done.nr_t = t;
}

void isp_iq_by_gain(unsigned gain, unsigned intt)
{
	if (!iq_ok)
		return;
	nr_apply(gain, intt);
	if (gain == done.gain)
		return;
	done.gain = gain;
	color_by_gain(gain);
	if (drc_on())
		drc_by_gain(gain);
}

/* Смена профиля на ходу: день <-> ночь под ИК.
 *
 * Сток при переключении просто загружает другой файл в тот же блок (API_ISP_LoadIspParam), и регуляторы
 * со следующего кадра считают по нему. У нас то же: переставить указатель, забыть «что уже записано» и
 * пройти запуск заново — гамма, кривая DRC и статические регистры встанут сразу, остальное доберёт
 * isp_iq_by_gain. Матрицу цвета вернёт isp_iq_by_wb: ночью кадр ч/б, и её никто не трогает. */
int isp_iq_set_night(int ispfd, int night, unsigned gain, unsigned intt)
{
	night = !!night;
	if (!iq_ok || night == iq_night || (night && !iq_have[1]))
		return 0;
	iq_night = night;
	iq = iq_buf[night];
	done.ccm_idx = ~0u;
	done.nr_g = done.nr_t = -1;
	done.gain = 0;
	printf("iq: действует %s профиль\n", night ? "ночной" : "дневной");
	if (isp_iq_start(ispfd, gain) < 0)
		return -1;
	isp_iq_by_gain(gain, intt);
	return 1;
}
