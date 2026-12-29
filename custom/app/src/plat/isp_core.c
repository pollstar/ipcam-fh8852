/*
 * isp_core.c — our own ISP implementation on top of /dev/mem, following the stock scheme.
 *
 * Why it instead of libisp/libispcore
 * ---------------------------------
 * Our V1.1.0.P12 libraries don't work on this board, and it is not a minor thing
 * that a shim could get around. `isp_core_get_buffer_address` requires nine
 * mappings, the physaddrs of seven of them come in a 72-byte structure from an
 * ioctl command that our isp.ko driver answers with a stub. The addresses of these regions
 * are neither in the driver nor in stock — in the working branch small regions don't exist
 * as an entity. The detailed analysis and three ruled-out workarounds are in
 * doc/fullhan-api.md, "analysing stock explained the dead end".
 *
 * The stock application (ISP V1.1.1 17.0.x) is built in a fundamentally different and simpler way:
 *
 *   mm_init()                opens /dev/mem with O_RDWR|O_SYNC
 *   isp_mmap(0xe8400000, 0x3240)   EXACTLY ONE mapping for the whole application
 *   Ispp_Init / Ispf_Init    direct register writes at offsets from it
 *   pkg_init / Isp_SetMode / Chip_Adapt_Init — empty stubs (bx lr)
 *
 * So the whole ISP is one register block and a table of constants. Exactly that is
 * reproduced here: libispcore is not needed, its buffer calculations and nine regions
 * are bypassed rather than fixed.
 *
 * Where the numbers come from
 * ------------------
 * From disassembling stock, not from guesses. The register tables are extracted by
 * custom/tools/gen_isp_regs.py — it executes a straight-line stretch of the ARM code of
 * Ispp_Init/Ispf_Init in an emulator and collects "offset -> value" pairs
 * (the compiler spread the constants over movw/movt pairs interleaved with str, they
 * can't be written out by hand). Two curves — gamma and LTM — are in .rodata, the addresses in .got;
 * the generator checks that they are monotonic and fails if an address or length is wrong.
 * The result is isp_regs_stock.h, 639 registers; it is not edited by hand.
 *
 * Frame geometry is not included: isp_set_geometry() computes it from the resolution
 * using the formulas of the stock SetInputPicSize / SetIspPicSize / SetIspPicCut.
 *
 * What has been verified on a live camera (21.12.2026)
 * ------------------------------------------
 *   devmem 0xe8400000 = 0x5A542093   the registers respond, this is the revision ID
 *   devmem 0xe8400080 = 0x60502010   a meaningful value (stock had already written here)
 *   the region is NOT listed in /proc/iomem — the driver has not claimed it, mmap will work
 *   the window repeats with a period of 0x4000, so 0x3240 fits inside
 *
 * What is not here
 * --------------
 * Auto exposure, white balance and other 3A: that is a separate layer on top of
 * the ISP statistics. Here is only bringing the ISP into a working state, i.e. what
 * isp_core_init and isp_core_resume do in stock before the ctrl_init calls.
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

/* Physical base of the ISP register block and its length — both from the stock
 * isp_core_init: isp_mmap(0xe8400000, ..., 0x3240). The length is not round because
 * this is exactly how much stock maps; there is no point rounding it up to a
 * page — mmap does that itself. */
#define ISP_REG_PHYS 0xe8400000u
#define ISP_REG_SIZE 0x3240u

/* Revision register: we use it to check that we have mapped the ISP and not emptiness.
 * The value was taken from a live camera; the comparison is non-strict — the low byte may
 * differ between die revisions, while the upper three identify the block. */
#define ISP_REG_ID 0x0000u
#define ISP_ID_EXPECT 0x5A542000u
#define ISP_ID_MASK 0xFFFFF000u

/* How far the window really accepts writes was found out on a live camera on 21.12.2026:
 * up to 0x1400 inclusive the registers keep what was written, from 0x1600 on
 * they read as zeros and don't hold the value, even with the pipeline started
 * (ctrl=5) and with isp_aclk/pix_clk enabled (both 214 MHz, enable_cnt=1 —
 * so clocking is not the issue).
 *
 * Why this does no harm. A check of all of stock for the register pointer
 * (ldr rX,[rY,#0x378]) showed: the WORKING ISP fits into 0x0..0xeb0 —
 * about a hundred functions, from isp_core_set_* and stat_* to the ctrl_run's, the maximum
 * being in cie_ctrl (0xeb0). None goes past 0x1400, and nobody ever reads from
 * the 0x1a40+ area: only a loop at the tail of Ispp_Init writes there.
 * The stock LTM function itself, Ispp_Statltm_SetLogTab, is an empty stub
 * (bx lr). So this write affects nothing in the working firmware.
 *
 * Therefore the LTM table is uploaded (so as not to diverge from stock), but its
 * rejection is not an error, and apply() reports it on a separate line,
 * not as a failure. */
#define ISP_LIVE_LIMIT 0x1400u

/* Geometry offsets — from the stock SetInputPicSize/SetIspPicSize/SetIspPicCut. */
#define REG_IN_SIZE_A 0x130u
#define REG_IN_SIZE_B 0x144u
#define REG_CUT_A 0x134u
#define REG_CUT_B 0x148u
#define REG_ISP_SIZE_A 0x138u
#define REG_ISP_SIZE_B 0x14cu
#define REG_ISP_SIZE_C 0x0d0u

/* The rest of what the stock SetIspPicSize (0x356618) writes besides size_word.
 * This is the block partitioning of the frame: the ISP cuts the picture into 32x32 blocks and into stripes,
 * and these registers set their number. Without them the pipeline is configured for the block grid
 * of the previous frame (or for a zero one after reset). */
#define REG_BLK_W3     0x490u	/* ((h/32-1)<<24) | (((2w/3)/32-1)<<16) */
#define REG_STRIPE_0   0x500u	/* 0 */
#define REG_STRIPE_1   0x504u	/* 0 */
#define REG_STRIPE_2   0x508u	/* 0x78007800 | ((h/32-1)<<16) | (w/32-1) */
#define REG_BLK_GRID   0x4e0u	/* read-modify: the upper 3 bits belong to the hardware */
#define REG_BLK_GRID_1 0x4e4u	/* 0 */
#define REG_BLK_GRID_2 0x4e8u	/* 0x0001fff1 */

/* Mask of enabled processing modules: the stock
 * isp_common_set_ipb_module_cfg (0x357c58) puts into it a word from
 * the settings as a whole. The after-boot value differs from the stock one
 * in two bits: 0 (stock sets it) and 13 (stock clears it). */
#define REG_IPB_MODULES 0x030u
#define IPB_MODULES_STOCK 0x00fedf83u

/* Side boundary and saturation: the stock setSideBoundaryAndSatParam
 * (0x362b34) modifies bit 3 of this register, taking it from bit 1 of byte
 * +0xc34 of the settings structure. In stock this bit is zero. */
#define REG_SIDE_SAT 0x590u
#define REG_WB_GAIN_LO 0x570u	/* white balance coefficients, positions 0 and 1 */
#define REG_WB_GAIN_HI 0x574u	/* positions 2 and 3 */

/* Black level: the stock isp_core_set_blc_init_cfg (0x354cd0) puts one
 * 16-bit value into both half-words of both registers. */
#define REG_BLC_A 0x13cu
#define REG_BLC_B 0x140u
#define BLC_CV2003 0x00300030u

#define REG_BYPASS_A 0x028u	/* module bypass bits: 1 = module off */
#define BYPASS_A_DRC (1u << 22)
#define BYPASS_A_NR3D (1u << 16)
#define BYPASS_A_NR2D (1u << 17)
#define REG_BYPASS_B 0x02cu
#define BYPASS_B_YNR (1u << 3)
#define BAYER_MASK (3u << 3)	/* same place: Bayer pattern, bits 3..4 */
#define REG_CHROMA_MODE 0xe0cu
#define CHROMA_MONO 1u		/* 1 = black and white, U and V exactly 128 */

/* Statistics windows: the stock setStatWinSize (0x3646ac) writes exactly these
 * eight registers as two identical sets. */
#define REG_STATWIN_A0 0x2acu	/* (field3 << 16) | (field2 << 8) | field1 */
#define REG_STATWIN_A1 0x2b0u
#define REG_STATWIN_A2 0x2b4u
#define REG_STATWIN_A3 0x2b8u
#define REG_STATWIN_A4 0x2bcu
#define REG_STATWIN_B0 0x2d0u	/* second set, same values */
#define REG_STATWIN_B1 0x2d4u
#define REG_STATWIN_B2 0x2d8u
#define REG_LINE_A     0x2e8u	/* (w*10+7)/8, rounded down to 8 */
#define REG_LINE_B     0x2f0u	/* the same with the top bit set */
#define REG_LINE_C     0x2f8u	/* 0x280 */
#define REG_LINE_D     0x300u	/* 0x80000280 */
#define REG_LINE_E     0x308u	/* ((w/4)*10+7)/8, rounded down to 8 */
#define REG_LINE_F     0x310u	/* the same with the top bit set */
#define REG_LINE_G     0x318u	/* = REG_LINE_E */
#define REG_LINE_H     0x320u	/* = REG_LINE_F */
#define REG_LINE_I     0x41cu	/* ((w/4)*10+7)/8 & 0xfff8 */
#define REG_LINE_J     0xaa8u	/* = REG_LINE_I */
#define REG_LINE_K     0x648u	/* 0x80000348 */
#define REG_LINE_L     0x658u	/* 0x80000348 */

/* VI sync signal polarities — bits 2..3 of the pkg ctrl register.
 * The stock vi_pol (0x35655c) asks the sensor for the "VI_POL" attribute and, only
 * if it answered something other than -1, rewrites these bits. */
#define REG_VI_POL_MASK 0x0du	/* bic r3,r3,#13 — bits 0, 2, 3 */
#define REG_VI_POL_SHIFT 2u

/* Pipeline start — the stock Isp_PkgEnable. */
#define REG_PKG_CTRL 0x100u
#define REG_PKG_MODE 0x034u

/* ISP core reset: the stock isp_core_system_reset (0x3528fc). It modifies two
 * fields by read-modify-write and does nothing else. */
#define REG_SYS_RESET_A 0x0f0u	/* bits 4..5 -> 1: source selection */
#define REG_SYS_RESET_B 0x0f4u	/* bits 0..1 -> 2: operating mode */

struct isp_core {
	int memfd;
	volatile uint8_t *regs;
	uint32_t width, height;
};

static struct isp_core core = { .memfd = -1 };

/* ------------------------------------------------------------ register access */

static inline void wr(uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(core.regs + off) = val;
}

static inline uint32_t rd(uint32_t off)
{
	return *(volatile uint32_t *)(core.regs + off);
}

/* Table upload with verification. Verification is mandatory: part of the window does not
 * accept writes — reads as zero even after a write (see ISP_LIVE_LIMIT below), and
 * some registers are narrower in bit width than the window (0x12345678 -> 0x12045678). Writing
 * silently into the dead zone is not acceptable: then "639 registers configured" means
 * nothing. Returns the number of registers that accepted the value. */
/* A switch for checking a version: at 1 the missing registers are not
 * applied. Set by the --no-extra-regs switch, see isp_core_no_extra(). */
static int no_extra;
static int no_gamma;
static int no_curve3;
static int no_ispp;
static int no_ispf;

void isp_core_no_gamma(int on)
{
	no_gamma = on ? 1 : 0;
}

/* Black-and-white mode: night with IR illumination. The register itself is written by apply_mono. */
static int mono;
static void apply_mono(void);
void isp_core_mono(int on)
{
	mono = on ? 1 : 0;
	apply_mono();
}

/* Tone compression (--drc). Off by default: it washes out the frame. */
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

/* Registers that the table generator did NOT extract.
 *
 * Found by comparing register snapshots: only those are taken that are STABLE in stock across two
 * independent snapshots (hence a setting, not a measurement) and at the same time are
 * zero with us, i.e. set neither by a table nor by geometry at all.
 *
 * The stability check is mandatory here: the neighbouring 0x1434 and 0x1438
 * looked exactly the same — non-zero in stock, zero with us — but between two
 * stock snapshots they FLOAT (0x017b -> 0x0167), i.e. they are measured
 * by the hardware, and writing them is pointless.
 *
 * The values were taken from a live stock at 1920x1080. What they mean has not been
 * worked out: they are not in Ispp_Init and Ispf_Init, and they can't be found among the constants in the stock
 * application — apparently they are computed on the way.
 *
 * 0x604..0x614 and 0x624..0x62c are the DRC statistics grid: the first for collection, the second
 * for application (setStatWindowSize, 0x36290c). The snapshot was taken from stock without
 * the factory profile and gave 9x16 windows of 8 steps; here is what stock computes
 * from the profile for 1920x1080: 18x19 of 16, the same day and night. The buffer (0x644)
 * is the same, 76800 B: the old grid occupied no more than 8 KiB of it. */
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

/* Skip window: registers with an offset in [skip_lo, skip_hi] are not written.
 * Needed for bisection — when it is known that the pedestal is introduced by
 * a table as a whole, but not by which register. Trying them one
 * by one is slow and risky, while this way a few runs are enough. */
static uint32_t skip_lo, skip_hi;
static const char *skip_tab;	/* which table the window applies to */

void isp_core_skip_range(uint32_t lo, uint32_t hi)
{
	skip_lo = lo;
	skip_hi = hi;
	/* Ispf only: we don't put the window on Ispp, it holds the configuration of the
	 * pipeline itself, and without it the pipeline does not start at all (checked: 0
	 * frames when either half of the addresses is skipped). */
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
			/* In the live area this is a real surprise: we name
			 * each such register individually, otherwise it can't be figured out. */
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

/* Editing bits on top of the current value: in places stock does not write a register
 * as a whole but does ldr -> orr/bic -> str. A table can't express this —
 * we don't know the initial value — so we repeat the operation itself. */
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

/* ------------------------------------------------------------------ mapping */

int isp_core_open(void)
{
	if (core.regs)
		return 0;

	/* O_SYNC is mandatory: otherwise register access goes through the cache.
	 * The flags are exactly the same as in the stock mm_init (0x1002). */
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
		/* We don't bail out: the point of the check is to catch a wrong address, not
		 * to reject an unfamiliar revision. But we must not stay silent about it. */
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

/* -------------------------------------------------------------------- geometry */

/* The stock functions encode a size as (h-1)<<16 | (w-1) — see SetInputPicSize:
 *   sub r2,r2,#1 ; sub r1,r1,#1 ; orr r2,r1,r2,lsl #16
 * Cropping (SetIspPicCut) is the same word, but without subtracting one. */
static inline uint32_t size_word(uint32_t w, uint32_t h)
{
	return ((h - 1) << 16) | (w - 1);
}

int isp_set_geometry(uint32_t width, uint32_t height)
{
	if (!core.regs)
		return -1;
	/* The fields in the registers are 13-bit (ubfx r1,r1,#0,#13 in the stock IspInPicCfg),
	 * i.e. the limit is 8192; but the meaningful top for this ISP is 1080p, see
	 * doc/fullhan-api.md about the cv2003 sensor. */
	if (!width || !height || width > 8192 || height > 8192) {
		fprintf(stderr, "isp: негодное разрешение %ux%u\n", width, height);
		return -1;
	}

	uint32_t sz = size_word(width, height);

	/* Sensor input. */
	wr(REG_IN_SIZE_A, sz);
	wr(REG_IN_SIZE_B, sz);

	/* Picture size at the ISP output — the same w/h, stock writes it in three places. */
	wr(REG_ISP_SIZE_A, sz);
	wr(REG_ISP_SIZE_B, sz);
	wr(REG_ISP_SIZE_C, sz);

	/* Cropping: without cropping it is 0 on both axes (the stock IspInPicCfg takes
	 * it from fields +28/+30 of the configuration, we have no cropping). */
	wr(REG_CUT_A, 0);
	wr(REG_CUT_B, 0);

	/* Block partitioning and line lengths. All the arithmetic is taken literally from
	 * SetIspPicSize (0x356618..0x356740) and checked by emulation: for
	 * 1920x1080 it gives exactly the same numbers stock computes.
	 *
	 * Stock divides by 3 by multiplying by 0xaaaaaaab with a shift by 33 —
	 * ordinary integer division, the compiler just avoids div. */
	uint32_t blk_w = width / 32 - 1;	/* r0 */
	uint32_t blk_h = height / 32 - 1;	/* r7 */
	/* umull with the multiplier 0xaaaaaaab gives 2w/3 in the high word, not w/3:
	 * 0xaaaaaaab/2^32 = 2/3. Stock then shifts by 5 and subtracts one. */
	uint32_t blk_w23 = (width * 2u / 3u) / 32u - 1u;

	/* Both fields are packed into the upper half (orr ip, r5, ip, lsl #16 at
	 * 0x356658) rather than stored as a number in the low bits. */
	wr(REG_BLK_W3, (blk_h << 24) | (blk_w23 << 16));
	wr(REG_STRIPE_0, 0);
	wr(REG_STRIPE_1, 0);
	wr(REG_STRIPE_2, 0x78000000u | 0x7800u | (blk_h << 16) | blk_w);

	/* 0x4e0 is the only read-modify register here: the upper three
	 * bits belong to the hardware, stock preserves them (and ip,ip,#0xe0000000). */
	wr(REG_BLK_GRID, (rd(REG_BLK_GRID) & 0xe0000000u)
			 | 0x0f0f0000u
			 | ((blk_h << 8) & 0x00ff00u)
			 | (blk_w & 0xffu));
	wr(REG_BLK_GRID_1, 0);
	wr(REG_BLK_GRID_2, 0x0001fff1u);

	/* Line lengths in bytes: 10 bits per sample, hence the factor 10 and the division
	 * by 8. Stock rounds down to eight (bic #7) and in the second copy sets
	 * the top bit — the "setting is valid" flag. */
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

	/* Statistics windows. The stock setStatWinSize (0x3646ac) computes them from
	 * the geometry: reads [0x138], takes from it the height (upper 12 bits) and the
	 * width (lower 12), divides by the window size and packs the quotients into fields.
	 *
	 * I have not reconstructed the formula. The function has two branches on bit 5 of field +0x3cb
	 * of the settings structure, and both give numbers other than the stock ones:
	 * stock has fields 14 and 24, while both branches make them almost equal at any
	 * window size. The other inputs (+0x3c9, +0x3ce, +0x3cf) are also from a
	 * structure that we don't have.
	 *
	 * So the values were taken as a snapshot from a live stock at 1920x1080 — i.e.
	 * these are WORKING numbers for our resolution, not computed ones. For
	 * another resolution they will have to be taken again, or the function read through.
	 * Without this write the registers stay in the after-boot state
	 * (0x000f1f1f — all fields at maximum), which stock does not leave. */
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

	/* Processing module mask. The value was taken from a live stock: the function
	 * isp_common_set_ipb_module_cfg puts it from the settings structure
	 * as a whole, and stock fills the structure itself from its config,
	 * which we don't have. It differs from the after-boot one in two bits:
	 * 0 is set, 13 is cleared. */
	wr(REG_IPB_MODULES, IPB_MODULES_STOCK);

	/* Bit 3 of register 0x590: stock takes it from bit 1 of byte +0xc34
	 * of the settings structure (setSideBoundaryAndSatParam, 0x362b34:
	 * ubfx ip,r3,#1,#1 -> bic #8 -> orr ip,lsl #3), and does so
	 * EVERY FRAME from drc_ctrl_run — it is a runtime controller, not
	 * a one-time setting.
	 *
	 * In a RUNNING stock the bit IS SET: two independent snapshots give
	 * 0x0590 = 0x0000000a (bits 1 and 3). Previously the bit was cleared
	 * here — that conclusion was drawn from the after-boot state of the register,
	 * when stock was not yet running, and it was a mistake.
	 *
	 * The register is four-bit, and the hardware does not hold bit 0: writing 0x0d
	 * from the table reads back as 0x0c, writing 0xff as 0x0e.
	 * So we set the value by editing bits, not by writing the whole word. */
	wr(REG_SIDE_SAT, rd(REG_SIDE_SAT) | 8u);

	/* White balance: with us red and blue were SWAPPED.
	 *
	 * The stock isp_core_set_wb_init_cfg (0x354d1c) receives three
	 * coefficients (R, G, B) and spreads them over FOUR positions according to
	 * a Bayer pattern table, whose index it takes from bits 3..4
	 * of register 0x28 (`ubfx lr, lr, #3, #2`). Green is put in twice:
	 *     0x570 = pos0 | pos1 << 16
	 *     0x574 = pos2 | pos3 << 16
	 *
	 * The pattern is the same for us and stock (0x28 = 0x0008db94, index 2), but
	 * the values are mirrored:
	 *
	 *     stock: [0x35c, 0x200, 0x200, 0x2e4]  R=860 G=512 B=740
	 *     was:   [0x2e4, 0x200, 0x200, 0x35c]  R=740 G=512 B=860
	 *
	 * Green 0x200 = 512 = 1.0x in both — it is the reference channel. But R and B
	 * are swapped: the register table was taken from the .rodata of the image, where
	 * the coefficients are in THEIR OWN order, and the generator took them as they are,
	 * without applying the layout by pattern.
	 *
	 * The values themselves have since been raised 1.215 times over the stock
	 * initial ones: after subtracting black (see isp_apply_picture) the old ones
	 * gave a green cast in light areas. Tuned on a grey wall under one lamp:
	 * U/V = 128/128 at all brightnesses. Pos0 (low word of 0x570) is
	 * red, pos3 is blue. Other light needs automatic
	 * balance, there is none yet. */
	wr(REG_WB_GAIN_LO, 0x02000415u);
	wr(REG_WB_GAIN_HI, 0x03830200u);

	core.width = width;
	core.height = height;
	return 0;
}

/* VI sync signal polarities — the stock sensorDp_setAttribute2Isp (0x3565b4).
 * It calls two hooks: vi_pol (0x35655c) and lf_yoffset (0x3565b0, an empty
 * stub `bx lr`). vi_pol asks the sensor for the "VI_POL" attribute and modifies
 * bits 2..3 of the pkg ctrl register — but ONLY if the sensor answered something other than -1.
 *
 * The stock cv2003 driver (get_sensor_attribute at 0x386ec4) knows exactly one
 * name — "WDR", and returns -1 for "VI_POL". So for this sensor the step
 * is empty, and the polarities stay as the register table set them. The function
 * is implemented anyway: its point is that a sensor CAN override them, and
 * another sensor on this board will be able to.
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

/* ----------------------------------------------------------------------- start */

int isp_core_init(uint32_t width, uint32_t height)
{
	if (isp_core_open() < 0)
		return -1;

	/* Core reset before uploading the tables — stock calls isp_core_system_reset
	 * right after mapping the registers and before isp_startup. Without it
	 * [0xf0] and [0xf4] stay in the after-boot state: bits
	 * 4..5 and 0..1 differ from the working ones. */
	{
		uint32_t v = rd(REG_SYS_RESET_A);
		wr(REG_SYS_RESET_A, (v & ~0x30u) | 0x10u);
		v = rd(REG_SYS_RESET_B);
		wr(REG_SYS_RESET_B, (v & ~0x03u) | 0x02u);
	}

	/* The order is the stock one: first Ispp (post-processing), then Ispf (front end),
	 * then the curves, then the geometry, and only then the pipeline start.
	 * It must not be changed: Ispf_Init rewrites some of the registers 0x28/0x2c
	 * that Ispp_Init has already touched. */
	size_t ok = 0, total = 0;
	/* The --no-ispp / --no-ispf switches: bisection while looking for
	 * which table adds a constant component to the frame brightness.
	 * Without them the only way is to try registers one by one, which is
	 * both slow and dangerous. */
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
	/* Gamma curve (0x690..0x890, 129 entries). In a LIVE STOCK this whole
	 * block is zero — checked with a register snapshot taken with
	 * ipcam running under the same conditions. The table is taken from Ispp_Init,
	 * i.e. stock writes it at initialisation but then zeroes it or
	 * does not apply it. The --no-gamma switch disables it for testing. */
	if (!no_gamma) {
		ok += APPLY(isp_gamma_regs);
		total += sizeof(isp_gamma_regs) / sizeof(isp_gamma_regs[0]);
	} else {
		puts("isp: гамма-кривую НЕ применяю (--no-gamma)");
	}
	ok += APPLY(isp_ltm_regs);
	total += sizeof(isp_ltm_regs) / sizeof(isp_ltm_regs[0]);
	/* Third curve, 0x0b4c..0x0c28. The generator did not extract it: the emulator of
	 * Ispp_Init/Ispf_Init does not fill this block, and 56 registers
	 * stayed zero, while in a live stock they are set. Found
	 * by comparing snapshots. The --no-curve3 switch disables it for testing. */
	if (!no_curve3) {
		ok += APPLY(isp_curve3_regs);
		total += sizeof(isp_curve3_regs) / sizeof(isp_curve3_regs[0]);
	} else {
		puts("isp: третью кривую НЕ применяю (--no-curve3)");
	}
	/* The missing registers go after the main tables, before the geometry:
	 * the geometry may rewrite some of them, and stock does the same. */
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

/* Colour correction matrix, 512 = 1.0; the rows are R, G, B at the output. Registers
 * 0x0a30..0x0a40 hold it row by row, two signed 13-bit numbers each
 * (isp_core_set_ccm_cfg, 0x360424).
 *
 * In the stock table it is the identity, i.e. raw sensor colours
 * went to the picture. Tuned 2026-12-26 on a live stream against photos of the same objects
 * (a red glass with blue-green, a yellow pen, a beige wall) under a warm
 * lamp and together with the saturation REG_SAT: they must not be changed separately. The sum
 * of each row is 512, so grey stays grey with any balance. */
#define REG_CCM 0xa30u
static const int ccm[10] = {
	1000, -500,   12,
	-280,  930, -138,
	  25, -250,  737,
	0	/* the tenth field is the first of three shifts, not needed */
};

static void apply_ccm(void)
{
	unsigned i;

	for (i = 0; i < 10; i += 2)
		wr(REG_CCM + i * 2, ((uint32_t)ccm[i] & 0x1fffu) |
		   ((uint32_t)ccm[i + 1] & 0x1fffu) << 16);
}

/* RGB -> YUV matrix, 1024 = 1.0, full range. The stock table holds
 * BT.601 coefficients (306/601/116), while the encoder writes BT.709 into the SPS (ffprobe:
 * color_space=bt709), and a player would decode the colours with a shift. We convert to
 * BT.709. The fields go in order: Y(R,G,B), U(R,G,B), V(R,G,B), two per register. */
#define REG_RGB2YUV 0xa60u
static const int rgb2yuv[10] = {
	 218,  732,   74,
	-117, -395,  512,
	 512, -465,  -47,
	0
};

/* Gains of the U and V rows, 64 = 1.0. Stock (cie_ctrl) recomputes these
 * two rows every frame from bytes 0x4e2/0x4e3 of the profile — that is how separate
 * gains of blue and red chroma are set in it. Its coefficients are BT.601; ours
 * stay BT.709, the scale is the same. */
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

/* Saturation: the low bits are the U and V gain (256 = 1.0), the upper half-word is
 * the ceiling of their deviation from 128. Checked on a live stream: 0x80 gives half
 * as much colour as 0x11c, and the 0xcc ceiling from the table cut red V by 41.
 * A gain above one is needed because YGAMMA raises brightness roughly
 * twofold and does not touch chroma, and without it colours are pale. */
#define REG_SAT 0xe08u
#define SAT_CV2003 0x03ff0180u

/* Noise reduction by sensor gain (U.6, 64 = 1.0x).
 *
 * The Ispp_Init/Ispf_Init tables set it very strong, and stock then weakens it every frame by the gain
 * (ynr_ctrl_run, nr2d_ctrl_run, nr3d_ctrl_run). We don't have these controllers, and the starting values wiped out
 * texture: the frame looked like a watercolour. Measured on a live stream, bypassing one at a time: YNR smears the most, but
 * detail comes back only if all three are bypassed. APC (sharpness) is still needed.
 *
 * At high gain NR3D comes back: it is temporal and spoils detail less than the others. The threshold was chosen by
 * eye, not checked in the dark; the 4x/3x gap keeps the mode from twitching at the boundary. */
#define NR_GAIN_ON  (4u * 64)
#define NR_GAIN_OFF (3u * 64)

void isp_core_nr_by_gain(unsigned gain)
{
	static int nr3d = -1;		/* -1 — not set yet */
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

	if (!core.regs)		/* not mapped yet: isp_core_start will apply */
		return;
	v = rd(REG_CHROMA_MODE);
	wr(REG_CHROMA_MODE, mono ? v | CHROMA_MONO : v & ~CHROMA_MONO);
}

/* Pattern when the sensor mirrors the frame: {normal, flip, mirror, both}, the stock
 * table 0x5b8ff8. The stock registers hold 2, because stock always
 * enables both reflections. */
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

/* Black level, colour and DRC. Deliberately departs from the stock tables: with them
 * the frame is washed out and black-and-white. Checked on a live stream 2026-12-26.
 *
 * Black: cv2003 delivers shadows on a pedestal. Without subtraction, white balance
 * multiplies it (violet shadows) and DRC with the gammas stretches it (washed-out frame).
 * 0x30 lowers black from 15 to 1; at 0x40 shadows are already clipped to zero.
 *
 * The isp_regs_stock.h table is generated, so the edits are here and not in it. */
static void isp_apply_picture(void)
{
	uint32_t v;

	wr(REG_BLC_A, BLC_CV2003);
	wr(REG_BLC_B, BLC_CV2003);

	apply_ccm();
	apply_rgb2yuv();
	wr(REG_SAT, SAT_CV2003);

	apply_mono();

	/* The pattern must match the reflection, otherwise red and blue swap
	 * places (0 and 2) or get mixed up with green (1 and 3). */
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

	/* After ISP_IOC_ARM_VI: it rewrites some of the registers. */
	isp_apply_picture();

	/* The stock Isp_PkgEnable, word for word:
	 *   [0x100] = 4 ; [0x34] = 5 ; [0x100] |= 1 */
	wr(REG_PKG_CTRL, 4);
	wr(REG_PKG_MODE, 5);
	/* The module mask MUST be set again here, immediately before
	 * the start. It is set in isp_core_init, but ioctl ISP_IOC_ARM_VI
	 * (isp_sensor_arm) overwrites it: when arming VI for the stream the driver
	 * rewrites register 0x30 with its own value.
	 *
	 * Measured by printing step by step: after isp_core_init and right up to the call of
	 * isp_sensor_arm the register holds the written 0x00fedf83, and immediately
	 * after it — 0x0096df83, i.e. bits 19, 21 and 22 are cleared. */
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

/* --------------------------------------------------- frame and statistics buffer */

/*
 * Without this step the very first ISP interrupt crashes the kernel: the handler
 * ispf_get_stat (isp.ko 0x1478) writes statistics through the pointer in field
 * +0xdc of the driver global, and it is zero.
 *
 * The chain was taken from stock (API_ISP_MemInit, 0x344258):
 *   isp_core_get_buf_size computes the sizes (does not touch memory), then one
 *   common pool buffer_malloc_withname(size, align=0x10000, "isp"), and inside
 *   it isp_malloc cuts the pieces — an ordinary allocator, not a system
 *   call. There is no separate statistics buffer: ispp_set_stat_addr (0x1124)
 *   puts into the hardware the frame address and frame address+0x2030, i.e. the statistics
 *   lie INSIDE the frame, and the frame stride is 0x60c8.
 *
 * The pool size was computed by emulating isp_core_get_buf_size for 1920x1080 and
 * matched a live stock: /proc/driver/vmm shows an "isp" block of
 * 3016 KiB at 0xa2f20000.
 *
 * We take the physaddr from libvmm and give it to the driver as is — we must not
 * make up addresses of our own here: putting arbitrary memory into the mapping fields
 * hangs the kernel hard (checked, a power cycle is needed).
 */
#define ISP_POOL_BYTES	(3016u * 1024u)
#define ISP_POOL_ALIGN	0x10000u
#define ISP_FRAME_STRIDE 0x60c8u	/* frame stride in the ISPP buffer */
#define ISP_STAT_OFFSET	0x2030u		/* statistics inside the frame */

/* Two commands, each with its own role — worked out from the handlers:
 *
 *   0x40786904 (branch isp_ioctl+0xc04, 0x52bc) — copies 120 bytes and
 *     lays them out into the driver global as TWO blocks of 40 bytes:
 *       global 0xac..0xd3 <- structure 0x00..0x27
 *       global 0xd4..0xfb <- structure 0x28..0x4f
 *     This is where the fields the interrupt handler reads come from:
 *       +0xb0 frame physaddr          <- structure +0x04
 *       +0xb4 its mapping             <- +0x08
 *       +0xb8 frame index             <- +0x0c
 *       +0xd0 number of frames        <- +0x24
 *       +0xd8 statistics size         <- +0x2c
 *       +0xdc statistics physaddr     <- +0x30
 *       +0xe0 statistics index        <- +0x34
 *       +0xf8 number of records       <- +0x4c
 *
 *   0x40016920 (branch isp_ioctl+0x1234, 0x58ec) — copies 88 bytes,
 *     spreads fields 0x18..0x3c over the ISP registers (0x2ec, 0x304, 0x30c,
 *     0x314 and on) and ioremaps a 512 B region from field +0x3c,
 *     after which it calls ispp_set_stat_addr.
 *
 * The crash in ispf_get_stat is cured by the FIRST: without it +0xdc is zero. */
#define ISP_IOC_SET_ADDRS 0x40786904u
#define ISP_IOC_SET_BUFS  0x40016920u

/* The ISP duty cycle. Stock drives it from its thread via API_ISP_Run
 * (0x34a8fc -> isp_core_run 0x35fbf0). We need three commands from it:
 *
 *   0x80786905 — fetch statistics, 120 B (stat_update 0x3585b0).
 *                In the driver this branch (isp_ioctl 0x510c) calls
 *                triBuf_switch_out for TWO rings: +0xb8 and +0xe0.
 *                Nobody else calls switch_out, i.e. without this
 *                command the rings do not rotate.
 *   0x40016911 — mark the statistics as processed, 1 byte = 1
 *                (isp_core_set_stat_ready 0x3545e4).
 *   0x40046909 — counters for monitoring a pipeline stall
 *                (handle_no_pic_end 0x355be8). */
#define ISP_IOC_GET_STAT   0x80786905u
#define ISP_IOC_STAT_READY 0x40016911u
#define ISP_IOC_GET_CNT    0x40046909u

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

/* The piece sizes are computed by isp_core_get_buf_size (stock 0x352ed8); for
 * 1920x1080 emulation gave these values, and they matched the reference:
 * the sum with alignment fits into the 3016 KiB of the "isp" block. */
static uint32_t buf_size_stat(uint32_t w, uint32_t h)
{
	uint32_t line = ((w / 4u) * 10u + 7u) >> 3;
	line = (line + 7u) & ~7u;
	return (h / 4u) * line;		/* 162 000 at 1920x1080 */
}

int isp_core_alloc_bufs(int ispfd, unsigned frames)
{
	uint32_t pool[3] = { 0, 0, 0 };
	uint8_t addrs[120];	/* 0x40786904 — fields for the interrupt handler */
	uint8_t bufs[88];	/* 0x40016920 — layout over the ISP registers */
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

	/* The pool layout was taken from a LIVE stock (an ispdump register snapshot with
	 * ipcam running, pool base 0xa2f20000) — no more guessing needed:
	 *
	 *   +0x000000    512 B  -> register 0xf8, the table with GOSD palettes
	 *   +0x000200  8 240 B  -> register 0x524
	 *   +0x002230 66 256 B  -> 0x4ec   (statistics)
	 *   +0x012500 20 480 B  -> 0x2f4
	 *   +0x017500  2 591 872 -> 0x2e4, 0x2ec, 0x2a0   FRAME
	 *   +0x290180    128 B  -> 0x2dc
	 *   +0x290200 162 048 B -> 0x304, 0x30c
	 *   +0x2b7b00 162 048 B -> 0x314, 0x31c, 0x418
	 *   +0x2df400 76 800 B  -> 0x644, 0x654
	 *
	 * My previous layout was back to front: I put the frame as the first
	 * piece and gave it to register 0x304, where stock has statistics, while
	 * 0x2e4 got the start of the pool. Hence Detect frame size 6348x0.
	 *
	 * We keep the stock offsets: they are verified by the hardware, and their sum exactly
	 * fits into the 3016 KiB block. */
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

	/* First command: fields for the interrupt handler (ispf_get_stat
	 * reads +0xdc). Offsets are from the layout as two blocks of 40 bytes. */
	memset(addrs, 0, sizeof addrs);
	/* +0xb0 is not a frame buffer but a buffer of statistics RECORDS: both
	 * ispp_get_stat (0x1304) and ispp_set_stat_addr (0x115c) take the stride
	 * to be 0x60c8 per frame, while a full frame takes 2 592 000 B. So
	 * a statistics piece goes here, of size frames * 0x60c8. */
	/* +0xb0 is the base from which ispp_set_stat_addr computes the addresses for
	 * registers 0x4ec and 0x524 (adding 0x2030 and 0x200 respectively).
	 * In stock it is the very start of the pool + 0x200, which gives in the registers
	 * 0x524 = base+0x200 and 0x4ec = base+0x2230. Checked against a snapshot. */
	memcpy(&addrs[0x04], &pa_r524, 4);	/* -> +0xb0 */
	/* We do NOT fill field +0xb4: the driver maintains it itself. Before ioremap it
	 * reads the previous mapping from there and does iounmap on it
	 * (0x5968 -> fh_ioremap -> 0x5978). A virtual address from libvmm
	 * is not a KERNEL mapping, and trying to remove it crashes
	 * __vunmap. Verified twice on the camera. */
	/* +0xd0 sets both the mapping size (0x60c8 * N) and the upper bound of the
	 * index — but the bound is INCLUSIVE: ispp_get_stat (0x12d0) branches
	 * away only when the index is STRICTLY greater, i.e. it lets through
	 * 0..N, while the mapping is made for N frames. With N equal to the number of
	 * frames, a write at the last index goes past the end of the mapping
	 * (verified: Unable to handle paging request, *pte=00000000).
	 * So we give one more. */
	{
		const uint32_t slots = frames + 1u;
		memcpy(&addrs[0x24], &slots, 4);	/* -> +0xd0 */
	}
	memcpy(&addrs[0x2c], &sz_stat, 4);	/* -> +0xd8 statistics size */
	/* We do NOT fill field +0xdc. Verified on the camera: the second command
	 * puts the ioremap result there, and before the call reads the old value and
	 * does iounmap on it (fh_ioremap, 0x3b4). By putting a physaddr there
	 * we make the kernel unmap something that is not a mapping —
	 * a crash in __vunmap from fh_ioremap (isp_ioctl+0x12bc). The physaddr for
	 * the mapping comes from the structure of the SECOND command, field 0x3c. */
	memcpy(&addrs[0x4c], &frames,  4);	/* -> +0xf8 number of records */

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

	/* Second command: layout over twelve ISP registers. The "field -> register"
	 * mapping is copied from the handler (0x59a8..0x5ad8):
	 *   0x18 -> 0x2ec                      0x24 -> 0x2f4, 0x2fc
	 *   0x1c -> 0x304, 0x30c               0x28 -> 0x644, 0x654
	 *   0x20 -> 0x314, 0x31c, 0x418, 0xaa4 0x34 -> 0x2e4
	 *   0x3c -> 0xf8 and ioremap 512 B -> +0xa4, then ispp_set_stat_addr
	 *
	 * At 0x3c is a table that the hardware itself reads every frame: the header
	 * 0x4000041c (64 words from address 0x41c * 4 = 0x1070 in the VPU) and the palettes
	 * of the four GOSD layers. The address of statistics buffer 0x524 used to go here,
	 * and the hardware overwrote the palette: indexed-colour layers were invisible. */
	memset(bufs, 0, sizeof bufs);
	memcpy(&bufs[0x18], &pa_frame, 4);	/* -> 0x2ec  frame */
	memcpy(&bufs[0x1c], &pa_r304,  4);	/* -> 0x304, 0x30c */
	memcpy(&bufs[0x20], &pa_r314,  4);	/* -> 0x314, 0x31c, 0x418 */
	memcpy(&bufs[0x24], &pa_r2f4,  4);	/* -> 0x2f4, 0x2fc */
	memcpy(&bufs[0x28], &pa_r644,  4);	/* -> 0x644, 0x654 */
	memcpy(&bufs[0x34], &pa_frame, 4);	/* -> 0x2e4  the same frame */
	memcpy(&bufs[0x3c], &pa_pkg,   4);	/* -> 0xf8, ioremap 512 B -> +0xa4 */

	if (ioctl(ispfd, ISP_IOC_SET_BUFS, bufs) != 0) {
		fprintf(stderr, "isp: ioctl 0x%08x (регистры): %s\n",
			ISP_IOC_SET_BUFS, strerror(errno));
		return -1;
	}

	printf("isp: буферы разложены по регистрам (%u кадров)\n", frames);
	return 0;
}

/* One turn of the ISP duty cycle: fetch the statistics and release them.
 *
 * CORRECTION after the analysis: the earlier claim that without this
 * "the rings do not rotate and the pipeline stalls" is WRONG. First,
 * triBuf serves STATISTICS buffers, not image frames.
 * Second, a run with --no-run (not a single turn) gave 664 started
 * frames and exactly the same 2 completions as with the duty cycle — so
 * this cycle does not affect the passage of frames at all.
 *
 * Returns 0 if the statistics
 * were fetched, -1 on a command error. */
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
