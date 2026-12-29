/*
 * Auto exposure on top of our own ISP.
 *
 * Why our own controller. Stock AE is a large algorithm: weighted metering
 * by zones in three modes (ae_metering, 0x35c594), weight tables, a synchronisation
 * queue (putAeSyncQueue/getAeSyncQueue), EV routes, a histogram.
 * There is no need to reproduce all of it: for a working camera a
 * stable controller on the same measurement the hardware makes is enough.
 *
 * What is taken from stock (analysis of isp_core_ae_awb_run, 0x355d2c):
 *
 *   ioctl -> stat_update -> isp_core_set_stat_ready -> ae_run -> Awb_Ctrl
 *
 * and inside ae_run (0x35bdf0) the order is as follows (updateAeStatus, 0x367b9c):
 *
 *   target brightness  = [core+0x28] >> 4   (updateTarLuma)
 *   current brightness = [core+0x24] >> 4   (updateCurrLuma)
 *   error              = [0x28] - [0x24]    (updateErrLuma)
 *   then exposure time, gains and EV are updated
 *
 * That is, stock runs a proportional controller on the difference between target and
 * measured brightness. The same is done here, but the brightness is taken directly
 * from the ISP statistics buffer, which we read anyway.
 *
 * One more stock detail that matters for behaviour: in ae_metering the brightness
 * is obtained as the ROOT of a weighted sum shifted by 12 bits
 * (lsl #12 -> ae_isqrt, 0x35d308). This is gamma metering: it compresses the top of the scale
 * and keeps one brightly lit corner from dragging the whole exposure. The
 * same technique is used here.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "isp_ae.h"
#include "isp_sensor.h"
#include "isp_stat.h"

/* cv2003 exposure limit in lines; a frame is 1350. */
#define INTT_MIN	2u
#define INTT_MAX	1340u		/* almost the full frame */

/* Lamps flicker at 100 Hz. If the exposure time is not a multiple of the period, dark
 * bands run over the frame. 10 ms is 337.5 lines (1350 lines at 25 fps),
 * so the exposure time moves in steps 337, 675, 1012 and 1340 (the fourth
 * is cut by the limit), and gain fills in between them. */
#define FLICKER_STEPS	4u
#define FLICKER_LINES(n) ((n) * 675u / 2u)

/* Shorter than the first step — only under strong overexposure. Bands and overexposure can't
 * both be removed: a lamp in the frame gave a brightness of 580 at 337 lines with a target of 40
 * (white frame, false colours), while the exposure for the target is 5 lines, bands and crushed
 * shadows (2026-12-26). So up to SHORT_ENTER targets we tolerate overexposure without bands,
 * beyond that we shorten, but only down to SHORT_LUMA targets. Back — when even at 337
 * lines it won't be brighter than SHORT_LUMA; the gap between the numbers prevents jumping. */
#define SHORT_ENTER	3u
#define SHORT_LUMA	2u

/* Gain in U.6 format: 64 = 1.0x, 2048 = 32.0x. */
#define GAIN_MIN	64u
#define GAIN_MAX	2048u

/* Target brightness in statistics units. This is a linear signal BEFORE the gammas, and
 * the scale is wider than 255. Measured on the camera: 18 -> mean frame brightness 74,
 * 34 -> 105, 65 -> 141. */
#define TARGET_DEFAULT	40u

/* Dead band in percent of the target. We enter the narrow one and leave the
 * wide one: otherwise the exposure jitters around the target. */
#define BAND_ENTER_PCT	6
#define BAND_LEAVE_PCT	15

/* Fraction of the correction per step, in percent, and the limit of one step, as a factor. */
#define STEP_PCT	70
#define STEP_LIMIT	4u

struct ae_state {
	int		on;
	unsigned	target;		/* target brightness */
	unsigned	intt;		/* current exposure time (lines) */
	unsigned	gain;		/* current gain U.6 */
	int		settled;	/* how many steps in a row inside the band */
	int		short_mode;	/* strong overexposure: exposure shorter than 10 ms */
	unsigned long	steps;
};

static struct ae_state ae;

/*
 * Integer square root, like ae_isqrt in stock (0x35d308): Newton's
 * method on integers, no floating point.
 */
static uint32_t isqrt_u32(uint32_t v)
{
	uint32_t x, y;

	if (v == 0)
		return 0;
	x = v;
	y = (x + 1) / 2;
	while (y < x) {
		x = y;
		y = (x + v / x) / 2;
	}
	return x;
}

/*
 * Frame brightness metering from the ISP statistics buffer.
 *
 * Returns the brightness (linear, may exceed 255) or -1 if
 * the statistics are not ready.
 *
 * Gamma metering modelled on stock: the sum of squares of block means, then
 * the root. Squaring gives more weight to bright blocks, so overexposure
 * is noticed earlier than with a plain mean.
 */
static int measure_luma(void)
{
	static struct isp_stat st;
	uint64_t acc = 0;
	unsigned p, i;

	if (isp_stat_read(&st) < 0)
		return -1;

	/* All four channels: green gets double weight. */
	for (p = 0; p < STAT_PLANES; p++) {
		for (i = 0; i < STAT_CELLS; i++) {
			uint32_t mean = st.sum[p][i] / STAT_CELL_PX;

			acc += (uint64_t)mean * mean;
		}
	}
	return (int)isqrt_u32((uint32_t)(acc / (STAT_PLANES * STAT_CELLS)));
}

/*
 * Split the exposure (lines * gain U.6) into exposure time and gain.
 * First the longest 10 ms step that fits, the rest
 * by gain: exposure time adds no noise, gain does. Below the first
 * step — only in short mode.
 */
static void split_exposure(uint32_t ev, unsigned *intt, unsigned *gain)
{
	unsigned n, lines = FLICKER_LINES(1);

	if (ae.short_mode) {
		*intt = ev / GAIN_MIN;
		if (*intt < INTT_MIN)
			*intt = INTT_MIN;
		if (*intt > lines)
			*intt = lines;
		*gain = GAIN_MIN;
		return;
	}

	for (n = FLICKER_STEPS; n > 1; n--) {
		unsigned l = FLICKER_LINES(n);

		if (l > INTT_MAX)
			l = INTT_MAX;
		if (ev >= l * GAIN_MIN) {
			lines = l;
			break;
		}
	}

	*intt = lines;
	*gain = ev / lines;
	if (*gain < GAIN_MIN)
		*gain = GAIN_MIN;
	if (*gain > GAIN_MAX)
		*gain = GAIN_MAX;
}

int isp_ae_init(unsigned target)
{
	memset(&ae, 0, sizeof(ae));

	ae.target = target ? target : TARGET_DEFAULT;

	/* We start from the first 10 ms step without gain: it suits
	 * ordinary room light, and convergence from it takes a few steps. */
	ae.intt = FLICKER_LINES(1);
	ae.gain = GAIN_MIN;

	if (cv2003_exposure_lines(ae.intt) != 0) {
		fprintf(stderr, "ae: начальная выдержка не задана\n");
		return -1;
	}
	if (cv2003_gain_u6(ae.gain) != 0) {
		fprintf(stderr, "ae: начальное усиление не задано\n");
		return -1;
	}

	ae.on = 1;
	printf("ae: запуск, цель %u, выдержка %u, усиление %u/64\n",
	       ae.target, ae.intt, ae.gain);
	return 0;
}

void isp_ae_close(void)
{
	ae.on = 0;
}

/*
 * Choose the mode and return the target for it. need is the exposure at which
 * the brightness equals the ordinary target.
 */
void isp_ae_set_target(unsigned target)
{
	ae.target = target ? target : TARGET_DEFAULT;
}

static unsigned pick_target(uint32_t need)
{
	const uint32_t first = FLICKER_LINES(1) * GAIN_MIN;

	if (ae.short_mode ? need >= first / SHORT_LUMA :
			    need < first / SHORT_ENTER) {
		ae.short_mode = !ae.short_mode;
		ae.settled = 0;
	}
	return ae.short_mode ? ae.target * SHORT_LUMA : ae.target;
}

/*
 * One controller step. Called once every few frames: the measurement lags
 * behind the action, and frequent steps cause oscillation.
 *
 * The metering is linear, so the required exposure is obtained by multiplying by
 * target/brightness, without searching.
 */
int isp_ae_step(struct isp_ae_info *info)
{
	int luma, err, band;
	int changed = 0;
	unsigned intt, gain, target;
	uint32_t ev, want;

	if (!ae.on)
		return -1;

	luma = measure_luma();
	if (luma < 0)
		return -1;

	ae.steps++;

	ev = ae.intt * ae.gain;
	target = pick_target((uint32_t)((uint64_t)ev * ae.target /
					(luma ? luma : 1)));

	if (info) {
		info->luma = (unsigned)luma;
		info->target = target;
		info->intt = ae.intt;
		info->gain = ae.gain;
		info->settled = ae.settled;
	}

	err = abs((int)target - luma);
	band = ae.settled ? BAND_LEAVE_PCT : BAND_ENTER_PCT;
	if (err * 100 <= (int)target * band) {
		if (ae.settled < 1000)
			ae.settled++;
		return 0;
	}
	ae.settled = 0;

	want = (uint32_t)((uint64_t)ev * target / (luma ? luma : 1));
	if (want > ev * STEP_LIMIT)
		want = ev * STEP_LIMIT;
	if (want < ev / STEP_LIMIT)
		want = ev / STEP_LIMIT;
	if (want > ev)
		ev += (want - ev) * STEP_PCT / 100;
	else
		ev -= (ev - want) * STEP_PCT / 100;

	split_exposure(ev, &intt, &gain);

	/* Apply only what has changed: no need for extra I2C writes. */
	if (intt != ae.intt) {
		if (cv2003_exposure_lines(intt) != 0)
			return -1;
		ae.intt = intt;
		changed |= 1;
	}
	if (gain != ae.gain) {
		if (cv2003_gain_u6(gain) != 0)
			return -1;
		ae.gain = gain;
		changed |= 2;
	}

	if (info) {
		info->intt = ae.intt;
		info->gain = ae.gain;
	}
	return changed;
}
