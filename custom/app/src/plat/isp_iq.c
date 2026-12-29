/*
 * isp_iq.c — the factory picture profile of the sensor: gamma and DRC.
 *
 * Stock keeps the image tuning not in code but in the file
 * sensor/<sensor>_attr.hex (also _night_ and _whitelight_). It is the whole
 * isp_core parameter block, 0x1378 bytes, XORed with a 16-byte key. API_ISP_LoadIspParam
 * copies it into the block, and every frame the *_ctrl_run controllers compute from it
 * the registers for the current gain. The isp_regs_stock.h tables are the built-in values of
 * Ispp_Init/Ispf_Init, they contain no profile: with them both gammas are strong and come one after the other
 * (0.125 -> 0.42 twice), which is why the frame is washed out.
 *
 * Two stock controllers are reproduced here, from the decompilation (doc/disasm/c):
 *
 *   gamma_ctrl_run + get_gamma   the curves go to the driver with command 0x40046924,
 *                                it uploads them in the frame interrupt and itself sets
 *                                bypass bits 2 and 8 of register 0x2c
 *   drc_ctrl_run + getDrcCurve   registers 0x594..0x600 by gain, the curve —
 *                                with command 0x40016923 (129 words into 0x690)
 *
 * and two colour controllers:
 *
 *   ccm_ctrl_run                 the colour correction matrix (0xa30..0xa44): the profile
 *                                has four of them, for different light, stock blends two
 *                                adjacent ones by the position found by auto white balance
 *   yc_ctrl_run                  saturation, its ceiling and contrast by gain
 *                                (0xe00, 0xe08), U and V gains
 *
 * setStatWindowSize is not reproduced (DRC statistics windows, 0x604..0x62c): the values
 * there were taken from a live stock (isp_extra_regs in isp_core.c). They differ
 * from what the profile would give (a 9x16 grid instead of 29x51), but are consistent with
 * each other.
 *
 * Field offsets are within the parameter block; their SDK names are unknown, so they
 * are named by controller and meaning.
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

/* Module enable bits, byte 0x11 of the block. */
#define IQ_EN_B		0x11u
#define IQ_EN_CCM	0x02u
#define IQ_EN_YIE	0x08u
#define IQ_EN_CIE	0x10u
#define IQ_EN_GAMMA	0x40u
#define IQ_EN_DRC	0x80u

/* Gamma. */
#define IQ_GAMMA_MODE	0x591u	/* bits 0..1 mode, 2..3 Y selection, 4..5 C selection */
#define IQ_GAMMA_Y_USER	0x59cu	/* 160 x u16, 10 bit */
#define IQ_GAMMA_C_USER	0x6dcu
#define IQ_GAMMA_Y_CUR	0x81cu	/* the curves the profile was taken with */
#define IQ_GAMMA_C_CUR	0x95cu
#define GAMMA_BYTES	0x140u
#define GAMMA_SEL_USER	3u
#define REG_GAMMA_MODE	0xa78u
#define GAMMA_MODE_BIT	0x10u

/* Colour. The matrix is 24 bytes: nine signed 13-bit coefficients (512 = 1.0)
 * and three shifts, two per word, as in the registers. The white point is R/G and B/G of grey
 * under the light the matrix was taken for, 4096 = 1.0; they go from cold
 * light to warm. Our measurements of a grey wall (isp_awb.c: 0.49/0.57 and 0.70/0.46)
 * fall between the second and the third. */
#define IQ_CCM		0x238u
#define CCM_BYTES	24u
#define CCM_COUNT	4u
#define IQ_WP		0x210u	/* 4 x (u16 R/G, u16 B/G) */
#define REG_CCM		0xa30u

#define IQ_YIE_FLAGS	0x4c0u	/* bit 0 contrast by gain, bit 2 brightness */
#define IQ_CIE_FLAGS	0x4e0u	/* bit 0 saturation by gain, higher bits hue rotation */
#define IQ_CIE_MODE	0x4e4u	/* bit 0 chroma table, 2 threshold, 3 ceiling by gain */
#define REG_YIE		0xe00u
#define REG_SAT		0xe08u
#define REG_CHROMA	0xe0cu
#define REG_CIE_THR	0xeb0u

/* DRC. */
#define IQ_DRC_FLAGS	0xc34u
#define DRC_BY_GAIN	0x01u	/* per-gain tables instead of single values */
#define DRC_SIDE	0x02u
#define DRC_USER_CURVE	0x04u
#define DRC_ENABLE	0x80u
#define IQ_DRC_CURVE	0xcd0u
#define DRC_CURVE_BYTES	0x204u

#define ISP_IOC_DRC_CURVE 0x40016923u
#define ISP_IOC_GAMMA	  0x40046924u

/* What the driver expects (isp_ioctl: copy_from_user 0x28c and 0x208). The last word is
 * the "there is new data" flag: the frame interrupt sees it, uploads and clears it. */
struct drv_gamma {
	uint8_t  y[GAMMA_BYTES];
	uint8_t  c[GAMMA_BYTES];
	uint32_t y_on;		/* 0 -> the driver sets the YGAMMA bypass (0x2c bit 8) */
	uint32_t c_on;		/* 0 -> CGAMMA bypass (0x2c bit 2) */
	uint32_t update;
};

struct drv_drc {
	uint8_t  curve[DRC_CURVE_BYTES];
	uint32_t update;
};

/* Two profiles: day and night (under IR). iq points at the active one; all controllers read through it.
 * The night one is optional: without it the day tuning stays at night. */
static uint8_t iq_buf[2][IQ_SIZE];
static int iq_have[2];
static const uint8_t *iq = iq_buf[0];
static int iq_night;		/* the night one is active */
static int iq_ok;		/* the day one is loaded: the profile is in use at all */

/* The controllers' memory of "what has already been written". Reset on a profile change, so that everything is set anew. */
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
	/* The same check as in API_ISP_LoadIspParam: the upper half-word of the version. */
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

/* Auto exposure target in units of our metering (isp_ae.c: linear mean of the grid,
 * 10 bit).
 *
 * In stock the reference brightness is byte 0x38 (getStaticLumaRef), scale 0..255, while the
 * ae_metering measurement is a root: isqrt(X << 12) >> 4, where X is the 12-bit linear brightness.
 * Hence X = ref^2 / 16, in our 10 bits ref^2 / 64: for the daytime 94 this gives
 * 138. The previous target 40 was tuned to the built-in gammas, which boosted the signal
 * twice; with the profile gamma the frame is dark at it (median 48 out of 255). */
unsigned isp_iq_ae_target(void)
{
	unsigned ref = iq[0x38];

	return iq_ok && ref ? ref * ref / 64 : 0;
}

/* The stock interpolate (0x3582f0) and gainMapping (0x358418) for byte tables:
 * 12 values for gains 1x, 2x .. 2048x (U.6), a straight line between neighbours. */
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

/* drc_ctrl_run without statistics windows. */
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

/* yc_ctrl_run: yie_ctrl and cie_ctrl. */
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

/* The constant part of cie_ctrl. We don't touch bit 0 of register 0xe0c (chroma table):
 * we have no table, and the bit itself is taken by black-and-white mode (isp_core_mono).
 * Hue rotation (upper bits of 0x4e0) is zero in the cv2003 profiles and is not reproduced. */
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

/* ccm_ColorCorrection (0x361e7c): a blend of two matrices, the weight of the right one is pos out of 256. */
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

/* The place of the current light between the white points of the profile.
 *
 * Stock finds it with its own auto white balance (calcCTPos) in its own coordinates; our
 * auto balance is our own, and all we get from it is gains. But the gains are the inverses of
 * R/G and B/G of grey, and their ratio (R/G)/(B/G) = b_gain/r_gain grows monotonically from
 * cold light to warm: for the cv2003 points it is 0.37, 0.79, 1.44,
 * 2.57. That is what we interpolate by. */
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
	/* Small weight shifts are invisible to the eye, and writing on the fly is an extra risk. */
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

	/* gamma_SetMode (0x363a54): 0 — both off, 1 and 3 — both on,
	 * 2 — colour only. The register bit is set in all modes except 1. */
	if (mode)
		rmw(REG_GAMMA_MODE, GAMMA_MODE_BIT, mode == 1 ? 0 : GAMMA_MODE_BIT);
	/* We don't have stock's built-in curves (gamma_SetPreSetCurve); if the profile
	 * asks for them, we take the one it was taken with. */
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

	/* Without a curve of its own stock takes the built-in one; it is already uploaded by the
	 * isp_gamma_regs table (register 0x690), nothing to touch. */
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

/* Noise reduction and sharpness.
 *
 * In stock these are five controllers (apc, ynr, cnr, nr2d, nr3d) and several small ones (dead pixels, green
 * balance, purple fringing), about a thousand lines with tables in .rodata. Porting them by hand is a sure
 * way to get a formula wrong and hunt the error by eye, so the stock code was executed in an emulator with the factory
 * profile, and here are the ready register values over a grid of modes (isp_nr_stock.h). Between nodes
 * the nearest is taken: the grid step is half a stop, neighbouring sets differ little.
 *
 * The module bypasses are removed here too: with the built-in starting values NR2D, NR3D and YNR wiped out
 * texture, and isp_core_nr_by_gain switched them off; with the factory ones they work as in stock. */
#define REG_BYPASS_A 0x028u
#define BYPASS_A_NR (1u << 16 | 1u << 17)		/* NR3D, NR2D */
#define REG_BYPASS_B 0x02cu
#define BYPASS_B_NR (1u << 3 | 1u << 4 | 1u << 5)	/* YNR, CNR, APC */

/* Nearest grid node on a logarithmic scale: the boundary is the geometric mean of the neighbours. */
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
		/* bypasses come after the values, so that a module does not run a frame on the old ones */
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

/* Profile change on the fly: day <-> night under IR.
 *
 * On switching stock simply loads another file into the same block (API_ISP_LoadIspParam), and the controllers
 * compute from it from the next frame on. We do the same: move the pointer, forget "what has already been written" and
 * go through the start again — gamma, the DRC curve and the static registers are set at once, the rest is picked up by
 * isp_iq_by_gain. The colour matrix will be restored by isp_iq_by_wb: at night the frame is black-and-white and nobody touches it. */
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
