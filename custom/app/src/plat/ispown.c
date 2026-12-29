/*
 * ispown.c — probe of our own ISP: brings up the ISP via /dev/mem, without libispcore.
 *
 * What it checks and how it differs from viprobe
 * -----------------------------------------
 * viprobe brings up the input through the vendor libisp/libispcore and runs into the fact
 * that they require nine mappings with unknown physaddrs. Here the ISP
 * is configured by our own code following the stock scheme (isp_core.c), and of the vendor
 * SDK only the sensor and VPSS remain.
 *
 * The sign of success is not "the calls returned 0" but the movement of the frame counters in
 * /proc/driver/isp: IPF PIC_START/PIC_END and ISPP PIC_START/PIC_END. So the
 * probe reads them before and after and prints the difference: if the ISP counts frames,
 * the input pipeline is alive.
 *
 *   custom/tools/build.sh ispown        build
 *   custom/tools/probe_run.sh ispown    upload and run
 *
 * Steps:
 *   --regs-only   only map the registers and show a few, without writing;
 *                 a safe check that the address is right and the hardware responds
 *   --no-sensor   configure the ISP but don't touch the sensor: a check that writing
 *                 registers by itself does not crash the kernel
 *   --vpss-mem-only  get as far as the VPSS memory brought up and stop, without touching
 *                 channel attributes: it is set_chn_attr that crashes the kernel if
 *                 the system memory has not been given to the driver
 *   --no-vpss     don't bring up VPSS: ISP and sensor as before, without an output channel.
 *                 This is how the probe behaved before vpss_core.c appeared —
 *                 and there were no frames that way: the MIPI receiver was silent
 *   --no-grab     don't read frames out during the hold (as it was before): the buffer
 *                 stays occupied, and input overflow is visible.
 *   --hold N      after the measurement wait N seconds WITHOUT stopping the stream, so that
 *                 the state can be looked at from outside (/proc/driver/mipi,
 *                 i2ctransfer). Without it deinit shuts the stream off (0x3000=1) right
 *                 after exit, and from outside an already stopped sensor is seen —
 *                 it is easy to draw a wrong conclusion from this
 *   (by default)  the full path: sensor -> ISP -> arm VI -> start -> counters
 *
 * The full path repeats the stock order (isp_core_resume, 0x354e30):
 *   sensor: init -> GPIO reset -> set_sns_fmt   (the resolution is taken from the driver)
 *   ISP:    register tables -> geometry
 *   VPSS:   memory -> input -> channel -> open  (vpss_core.c, past libdsp)
 *   ioctl 0x6919 on /dev/isp                    (arm VI and statistics)
 *   Isp_PkgEnable                               (pipeline start)
 *   sensor: kick                                (the stream is on)
 * and only then the counters are measured.
 *
 * VPSS is here not to output a picture but to test a hypothesis: the sensor is fine
 * and streaming, but the MIPI receiver does not count a single frame. In stock the input is brought up
 * together with FH_VPSS_SetViAttr/OpenChn, and it seems the receiver is switched on only
 * when a channel to put frames into is open.
 *
 * Caution is not superfluous: writing to ISP registers with a wrong address or
 * order has already hung this camera hard (see doc/fullhan-api.md, "don't
 * substitute the ISP buffer size"), so the steps are separated and by default
 * the probe writes nothing longer than needed for the measurement.
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>	/* for a frame snapshot: mmap of physical memory */

#include "isp_core.h"
#include "isp_sensor.h"
#include "vpss_core.h"
#include "isp_ae.h"
#include "isp_awb.h"
#include "media_consumers.h"
#include "venc_core.h"

/* Resolution: ISP and VPSS in stock work at 1080p, the cv2003 sensor can do no
 * more (four mode tables, all 1080p). 1440p is upscaling in VPSS. */
#define ISP_W 1920
#define ISP_H 1080

/* VPSS channel. Zero is the main pipeline in stock. */
#define VPSS_CHN 0

/* The second byte of the mode table record that stock gives to mipi_init
 * (tbl.byte13). The table is in .bss, the value is not in the image; zero is the same
 * as for the other fields of the linear mode. If the receiver does not come up, this is
 * the first thing worth trying out (the values are small: 0..3). */
/* MIPI data rate code for register 0x28. Table from isp.ko
 * (.rodata+0x2a9c): 9 = 800~999 Mbps — that is what a live stock holds. */
#define MIPI_RATE_CODE_DEFAULT 9

struct isp_counters {
	long ispp_start, ispp_end, ipf_start, ipf_end, overflow;
	long resets;		/* ISP Soft Reset: one per overflow */
	int have_total;		/* found the HISTORY TOTAL block — the values are reliable */
	int ok;
};

/* Frame counters from /proc/driver/isp. We parse by substring, not by line
 * number: the output format depends on the driver version. */
static struct isp_counters read_counters(void)
{
	struct isp_counters c;
	memset(&c, 0, sizeof(c));

	FILE *f = fopen("/proc/driver/isp", "r");
	if (!f) {
		perror("/proc/driver/isp");
		return c;
	}

	char line[256];
	while (fgets(line, sizeof(line), f)) {
		/* The file has two blocks with similar names: the current one and HISTORY TOTAL.
		 *
		 * We read BOTH, but "Total" takes priority. The reason: the current
		 * counters are zeroed at every ISP reset, and there is
		 * one reset per frame (measured 400 for 401 frames). So the current ones
		 * almost always show zeros although frames are flowing — and runs
		 * seem to diverge for no reason.
		 *
		 * Lines of the Total block differ by the word "Total" before "Count",
		 * and that is how we recognise them. */
		long v;
		const char *colon = strrchr(line, ':');
		int is_total;

		if (!colon || sscanf(colon + 1, "%ld", &v) != 1)
			continue;

		is_total = strstr(line, "Total") != NULL;

		if (strstr(line, "ISPP PIC_START")) {
			if (is_total || !c.have_total)
				c.ispp_start = v;
		} else if (strstr(line, "ISPP PIC_END")) {
			if (is_total || !c.have_total)
				c.ispp_end = v;
		} else if (strstr(line, "IPF PIC_START")) {
			if (is_total || !c.have_total)
				c.ipf_start = v;
		} else if (strstr(line, "IPF PIC_END")) {
			if (is_total || !c.have_total)
				c.ipf_end = v;
		} else if (strstr(line, "ISPP OVERFLOW")) {
			if (is_total || !c.have_total)
				c.overflow = v;
		} else if (strstr(line, "ISP Soft Reset")) {
			/* Printed twice: outside the Total block and inside it.
			 * We take the last one seen. */
			c.resets = v;
			continue;
		} else {
			continue;
		}

		if (is_total)
			c.have_total = 1;
	}
	fclose(f);
	c.ok = 1;
	return c;
}

static void print_counters(const char *tag, const struct isp_counters *c)
{
	printf("%s: ISPP %ld/%ld  IPF %ld/%ld  overflow %ld  resets %ld%s\n",
	       tag, c->ispp_start, c->ispp_end, c->ipf_start, c->ipf_end,
	       c->overflow, c->resets,
	       c->have_total ? "" : "  (!) current values only, Total not found");
}

/* A few telling registers: ID, gamma table, geometry, start. */
static void dump_regs(void)
{
	static const struct {
		uint32_t off;
		const char *what;
	} probe[] = {
		{ 0x0000, "revision ID" },
		{ 0x0080, "gamma [0]" },
		{ 0x0100, "pkg ctrl" },
		{ 0x0034, "pkg mode" },
		{ 0x0130, "input size" },
		{ 0x0138, "ISP size" },
		{ 0x0694, "gamma curve [0]" },
		{ 0x04e0, "block grid" },
		{ 0x02e8, "line length" },
		{ 0x0490, "blocks of w/3" },
	};

	for (size_t i = 0; i < sizeof(probe) / sizeof(probe[0]); i++)
		printf("  [0x%04x] %-18s = 0x%08x\n", probe[i].off, probe[i].what,
		       isp_core_read(probe[i].off));
}

/* Dump a frame from physical memory into a file.
 *
 * The planes lie separately: Y of size width*height and UV half
 * as large (NV12-like packing, 4:2:0). We write them one after another, so that
 * the file can be fed to an ordinary raw frame viewer.
 *
 * We take the line stride equal to the width: for channel 0 it matches it, as
 * is visible in the driver report (the "line stride" field of block 0x1350 equals 0xa00
 * at width 2560). If it ever does not match, the picture will slide into a
 * slanted staircase — that is noticed by eye at once.
 */
static void dump_frame(const char *path, const struct vpss_frame *fr)
{
	size_t y_size = (size_t)fr->width * fr->height;
	size_t c_size = y_size / 2;
	int memfd;
	FILE *f;
	void *y, *c;

	memfd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (memfd < 0) {
		fprintf(stderr, "snapshot:  /dev/mem: %s\n", strerror(errno));
		return;
	}
	y = mmap(NULL, y_size, PROT_READ, MAP_SHARED, memfd, fr->paddr);
	c = mmap(NULL, c_size, PROT_READ, MAP_SHARED, memfd, fr->paddr_c);
	if (y == MAP_FAILED || c == MAP_FAILED) {
		fprintf(stderr, "snapshot:  mmap: %s\n", strerror(errno));
		if (y != MAP_FAILED)
			munmap(y, y_size);
		if (c != MAP_FAILED)
			munmap(c, c_size);
		close(memfd);
		return;
	}

	f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "snapshot:  %s: %s\n", path, strerror(errno));
	} else {
		fwrite(y, 1, y_size, f);
		fwrite(c, 1, c_size, f);
		fclose(f);
		printf("snapshot:  %s, %ux%u, Y %zu B + UV %zu B\n",
		       path, fr->width, fr->height, y_size, c_size);
	}

	munmap(y, y_size);
	munmap(c, c_size);
	close(memfd);
}

int main(int argc, char **argv)
{
	/* Line-buffered output. Without this stdout is fully buffered, stderr is
	 * not, and failure messages get printed in the middle of other lines: the
	 * set_ldc_cfg failure was once already attributed to the neighbouring command, and
	 * looking for it took a whole session. */
	setvbuf(stdout, NULL, _IOLBF, 0);

	int regs_only = 0, no_sensor = 0, no_vpss = 0, hold = 0, no_grab = 0;
	unsigned dump_every = 0;	/* --dump-every N: a snapshot of every N-th frame */
	int no_run = 0, no_kick = 0, no_frm_ctrl = 0;
	const char *dump_path = NULL;
	unsigned exposure = 0;
	unsigned gain = 0;	/* --gain: sensor gain in U.6, 64 = x1.0 */
	int flipmirror = -1;		/* -1 = don't touch the register */
	/* --rearm N: resend ARM_VI (0x6919) every N sampling loop turns.
	 * A hypothesis check: ARM_VI sets [0x364] = 1, on which the very first
	 * interrupt calls init_isp, and that sets isp_pipeline_ok_flag = 1
	 * (confirmed: .LANCHOR0+8) and initialises the rings anew. If
	 * frame completions stop because there is nobody left to
	 * raise the flag, resending should give new ISPP PIC_END. */
	int rearm = 0;
	int vpss_up = 0, vpss_mem_only = 0, no_arm = 0, no_start = 0, no_mipi = 0;
	int use_ae = 0;
	int use_awb = 0;	/* --awb: automatic white balance */
	unsigned ae_target = 0;
	int no_consumers = 0;	/* --no-consumers: don't open frame consumers */
	/* --venc: bring up and start the H.264 encoder before starting the pipeline.
	 * Checks the hypothesis of a closed loop "ISP -> ring buffer ->
	 * encoder -> interrupt back into VPU": in stock, in the middle of every
	 * frame there are LP_WRSET/LP_DROP events, of which we have not a single one. */
	int use_venc = 0;
	unsigned kbps = 2048;	/* --kbps N[,M]: bitrate, and a new one from the middle of the hold */
	unsigned kbps2 = 0;
	const char *h264_path = NULL;	/* --h264 file: write the stream, enables --venc */
	/* --all-chn: configure all three VPSS channels, not only the zero one.
	 * Comparing the reports showed that stock has all three initialised. */
	int all_chn = 0;
	/* Size of VPSS channel 0. Zero = same as the ISP input. Stock keeps
	 * 2560x1440 here, i.e. upscaling: the cv2003 sensor can do no more than 1080p,
	 * and stock's ISP input is 1080p too. The switch is needed to compare with a
	 * live stock in the SAME output geometry. */
	uint32_t chn0_w = 0, chn0_h = 0;
	/* Effective size of channel 0: the encoder needs it too, hence not local. */
	uint32_t c0w = 0, c0h = 0;
	unsigned rate_code = MIPI_RATE_CODE_DEFAULT;
	int no_bufs = 0;
	/* How many frames to keep in the ISPP buffer: stock computes it from
	 * fields that are not in the analysed chain, so we set it with a switch. */
	unsigned frames = 2;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--regs-only"))
			regs_only = 1;
		else if (!strcmp(argv[i], "--no-sensor"))
			no_sensor = 1;
		else if (!strcmp(argv[i], "--no-vpss"))
			no_vpss = 1;
		else if (!strcmp(argv[i], "--no-consumers"))
			no_consumers = 1;
		else if (!strcmp(argv[i], "--venc"))
			use_venc = 1;
		else if (!strcmp(argv[i], "--h264") && i + 1 < argc) {
			h264_path = argv[++i];
			use_venc = 1;
		}
		else if (!strcmp(argv[i], "--kbps") && i + 1 < argc)
			sscanf(argv[++i], "%u,%u", &kbps, &kbps2);
		else if (!strcmp(argv[i], "--all-chn"))
			all_chn = 1;
		/* Don't enable the frame rate limiter (nr=120). A hypothesis
		 * check: stock has NEXT_EXPECT_PTS equal to zero, i.e. the
		 * limiter is not armed at all, while with us after set_frm_ctrl
		 * the expected timestamp turns out to be LESS than the current one — the driver waits for
		 * a moment that has already passed. */
		else if (!strcmp(argv[i], "--no-frm-ctrl"))
			no_frm_ctrl = 1;
		/* Don't apply the registers found by comparing snapshots. Needed to
		 * prove causality: it was with them that the pipeline started,
		 * and without them it must stall again. */
		else if (!strcmp(argv[i], "--no-extra-regs"))
			isp_core_no_extra(1);
		/* Don't write the gamma curve: in a live stock it is zero. */
		else if (!strcmp(argv[i], "--no-gamma"))
			isp_core_no_gamma(1);
		else if (!strcmp(argv[i], "--no-curve3"))
			isp_core_no_curve3(1);
		else if (!strcmp(argv[i], "--awb"))
			use_awb = 1;
		else if (!strcmp(argv[i], "--mono"))
			isp_core_mono(1);
		else if (!strcmp(argv[i], "--drc"))
			isp_core_drc(1);
		else if (!strcmp(argv[i], "--no-ispp"))
			isp_core_no_ispp(1);
		else if (!strcmp(argv[i], "--no-ispf"))
			isp_core_no_ispf(1);
		else if (!strcmp(argv[i], "--skip") && i + 2 < argc) {
			uint32_t lo = (uint32_t)strtoul(argv[++i], NULL, 0);
			uint32_t hi = (uint32_t)strtoul(argv[++i], NULL, 0);
			isp_core_skip_range(lo, hi);
		}
		/* Where to dump the first captured frame. */
		else if (!strcmp(argv[i], "--dump") && i + 1 < argc)
			dump_path = argv[++i];
		/* Exposure time in lines. There is no auto exposure: after initialisation
		 * the sensor stands at an almost full frame (1347 lines out of 1350), and
		 * in light the frame is overexposed. */
		else if (!strcmp(argv[i], "--exposure") && i + 1 < argc)
			exposure = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--gain") && i + 1 < argc)
			gain = (unsigned)strtoul(argv[++i], NULL, 0);
		/* Mirror and flip: bit 0 flip, bit 1 mirror. Stock has 3. */
		else if (!strcmp(argv[i], "--flipmirror") && i + 1 < argc) {
			flipmirror = (int)strtoul(argv[++i], NULL, 0);
		}
		/* Format WxH, for example --chn0 2560x1440 */
		else if (!strcmp(argv[i], "--chn0") && i + 1 < argc) {
			if (sscanf(argv[++i], "%ux%u", &chn0_w, &chn0_h) != 2) {
				fprintf(stderr, "ispown: --chn0 expects WxH, "
					"for example 2560x1440\n");
				return 1;
			}
		}
		else if (!strcmp(argv[i], "--vpss-mem-only"))
			vpss_mem_only = 1;
		else if (!strcmp(argv[i], "--no-arm"))
			no_arm = 1;
		else if (!strcmp(argv[i], "--no-start"))
			no_start = 1;
		else if (!strcmp(argv[i], "--no-mipi"))
			no_mipi = 1;
		else if (!strcmp(argv[i], "--rate-code") && i + 1 < argc)
			rate_code = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--no-bufs"))
			no_bufs = 1;
		else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
			frames = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--no-grab"))
			no_grab = 1;
		else if (!strcmp(argv[i], "--no-run"))
			no_run = 1;
		else if (!strcmp(argv[i], "--no-kick"))
			no_kick = 1;
		else if (!strcmp(argv[i], "--hold") && i + 1 < argc)
			hold = atoi(argv[++i]);

		else if (!strcmp(argv[i], "--ae")) {
			use_ae = 1;
			/* An optional number after it — target brightness. */
			if (i + 1 < argc && argv[i + 1][0] >= '0'
			    && argv[i + 1][0] <= '9')
				ae_target = (unsigned)strtoul(argv[++i], NULL, 0);
		}
		else if (!strcmp(argv[i], "--dump-every") && i + 1 < argc)
			dump_every = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--rearm") && i + 1 < argc)
			rearm = atoi(argv[++i]);
		else {
			fprintf(stderr,
				"usage: %s [--regs-only] [--no-sensor]"
				" [--no-vpss] [--vpss-mem-only] [--no-arm]"
				" [--no-start] [--no-mipi] [--rate-code N]"
				" [--no-bufs] [--frames N]"
				" [--hold N] [--no-grab] [--dump-every N]"
				" [--ae [luma]] [--awb] [--mono] [--drc]"
				" [--venc] [--h264 file] [--kbps N[,M]]\n",
				argv[0]);
			return 2;
		}
	}

	/* The order is the stock one (isp_core_init, 0x355f0c): first ioctl 0x690a on
	 * /dev/isp (in the driver this is isp_start), and only then the register
	 * mapping. So the device is opened here and not before the start. */
	/* media_process before /dev/isp, otherwise binding VPSS to the encoder
	 * is impossible: see media_process_open. */
	if (!regs_only && !no_consumers && media_process_open() < 0)
		return 1;
	int ispfd = open("/dev/isp", O_RDWR);
	if (ispfd < 0) {
		fprintf(stderr, "/dev/isp: %s\n", strerror(errno));
		return 1;
	}
	if (!no_start && isp_core_driver_start(ispfd) < 0) {
		close(ispfd);
		return 1;
	}

	if (isp_core_open() < 0) {
		close(ispfd);
		return 1;
	}

	printf("\n-- registers before setup --\n");
	dump_regs();

	if (regs_only) {
		printf("\n--regs-only: nothing written\n");
		isp_core_close();
		close(ispfd);
		return 0;
	}

	struct isp_counters before = read_counters();
	print_counters("\ncounters before", &before);

	/* We ask the sensor driver for the resolution rather than hardcoding it: the stock
	 * API_ISP_Init does the same (get_vi_attr before isp_core_init). ISP_W/ISP_H
	 * remain only as a fallback for --no-sensor. */
	uint32_t w = ISP_W, h = ISP_H;

	if (!no_sensor) {
		printf("\n-- sensor bring-up --\n");
		if (isp_sensor_up(&w, &h) < 0) {
			isp_core_close();
			close(ispfd);
			return 1;
		}
		/* Exposure time right after the sensor bring-up: the mode table is already
		 * applied, and our value will land on top of its 1347 lines. */
		if (flipmirror >= 0) {
			isp_core_flipmirror((unsigned)flipmirror);
			if (cv2003_flipmirror((unsigned)flipmirror) == 0)
				printf("sensor: mirror/flip = %d\n",
				       flipmirror);
			else
				fprintf(stderr, "sensor: failed to set mirror\n");
		}
		if (exposure) {
			if (cv2003_exposure_lines(exposure) == 0)
				printf("sensor: exposure %u lines\n", exposure);
			else
				fprintf(stderr, "sensor: failed to set exposure\n");
		}
		if (gain) {
			if (cv2003_gain_u6(gain) == 0)
				printf("sensor: gain %u (x%u.%02u)\n",
				       gain, gain / 64, (gain % 64) * 100 / 64);
			else
				fprintf(stderr, "sensor: failed to set gain\n");
		}
	}

	/* MIPI receiver. In stock the sensor driver does this (cv2003 calls
	 * mipi_init from its set_sns_fmt path), i.e. right after the
	 * sensor mode is known, and before configuring the ISP. The number of lanes we take from
	 * the sensor itself: cv2003 gives it under the name "lane_num". */
	if (!no_sensor && !no_mipi) {
		printf("\n-- MIPI receiver --\n");
		unsigned lanes = 1;
		int (*attr)(char *, uint32_t *) = isp_sensor_attr_hook();
		if (attr) {
			char nm[] = "lane_num";
			uint32_t v = 0;
			if (attr(nm, &v) == 0 && v)
				lanes = v;
		}
		if (isp_mipi_init(lanes, rate_code, 0) < 0) {
			isp_sensor_down();
			isp_core_close();
			close(ispfd);
			return 1;
		}
	}

	printf("\n-- ISP setup --\n");
	if (isp_core_init(w, h) < 0) {
		isp_sensor_down();
		isp_core_close();
		close(ispfd);
		return 1;
	}

	/* VI polarities from the sensor — the stock sensorDp_setAttribute2Isp stands
	 * exactly here, between IspInPicCfg and the pipeline start. For cv2003 the step is
	 * empty (it answers -1 to "VI_POL"), but we keep the order. */
	if (!no_sensor)
		isp_set_vi_pol(isp_sensor_attr_hook());

	printf("\n-- registers after setup --\n");
	dump_regs();

	if (no_sensor) {
		/* The VPU group must be created BEFORE exit, otherwise the kernel crashes.
		 *
		 * Any close of /dev/isp — whether explicit or at process
		 * termination — leads to vpu_drv_release (0xee9c), and that one
		 * unconditionally calls vpu_hw_reset -> vpu_loopbuf_reset ->
		 * vpu_get_cur_frm_pts64. The last one, at address 0xce50, reads
		 * [vpu][0x104] + 0x1b80, and the group pointer [0x104] is set
		 * only by vpu_create_grp (0xd470) — that is our sys_init_mem.
		 * Without it the pointer is zero, the read goes to address
		 * 0x1b80 and crashes the kernel; the process stays a zombie, the camera
		 * needs a reboot. The check at 0xce44 looks at
		 * [vpu][0xf8], not at the pointer itself, so it does not protect against a zero
		 * pointer — this is a driver flaw.
		 *
		 * So we bring up the VPSS system memory (it is what creates the
		 * group) even when we don't touch the sensor. */
		if (no_start) {
			/* We don't start the pipeline: it is enough to create the group, otherwise
			 * the exit will crash the kernel. */
			printf("\n--no-sensor: creating the VPU group so that the exit does not crash the kernel\n");
			if (vpss_open() == 0) {
				if (vpss_sys_init_mem() != 0)
					fputs("failed to create the group: the exit will crash"
					      " the kernel, the camera will need a reboot\n",
					      stderr);
				vpss_close();
			} else {
				fputs("failed to open /dev/isp for VPSS: the exit will crash the kernel\n",
				      stderr);
			}

			printf("\n--no-sensor --no-start: not starting the pipeline\n");
			isp_core_close();
			close(ispfd);
			return 0;
		}
		/* Otherwise we go on the usual way: buffers, arming VI, VPSS and
		 * pipeline start don't require a sensor — isp_sensor_arm is just an
		 * ioctl to /dev/isp, and the geometry is taken from ISP_W/ISP_H. This way we
		 * get a pipeline into which certainly not a single frame goes. */
		printf("\n--no-sensor: leaving the sensor alone but starting the pipeline\n");
	}

	/* Frame and statistics buffer. In stock this is API_ISP_MemInit — before
	 * arming VI. Without it the very first ISP interrupt crashes the kernel in
	 * ispf_get_stat: the handler writes statistics through a null pointer. */
	if (!no_bufs) {
		printf("\n-- frame and statistics buffer --\n");
		if (isp_core_alloc_bufs(ispfd, frames) < 0) {
			close(ispfd);
			isp_sensor_down();
			isp_core_close();
			return 1;
		}
	}

	/* Arm VI and statistics — ioctl 0x6919 to /dev/isp. In stock it stands
	 * exactly here: after configuring the registers and before Isp_PkgEnable. */
	printf("\n-- arming VI --\n");
	if (!no_arm && isp_sensor_arm(ispfd) < 0) {
		close(ispfd);
		isp_sensor_down();
		isp_core_close();
		return 1;
	}

	/* VPSS. The order is the stock one and mandatory: memory (system, then all
	 * channels) -> input -> channel attributes -> enable -> open. It must not be
	 * violated: without system memory the channel context base is zero and
	 * set_chn_attr crashes the kernel on a garbage pointer. */
	if (!no_vpss) {
		printf("\n-- VPSS: memory --\n");
		if (vpss_open() < 0)
			goto fail_vpss_open;
		if (vpss_init_mem_all() < 0)
			goto fail_vpss;

		/* A step for careful checking: the memory is up, channel attributes
		 * have not been touched yet. It is set_chn_attr that crashes the kernel if the context
		 * base is zero — so this is the boundary of what is safe. */
		if (vpss_mem_only) {
			printf("\n--vpss-mem-only: memory is set up, stopping here\n");
			vpss_close();
			close(ispfd);
			isp_sensor_down();
			isp_core_close();
			return 0;
		}

		printf("\n-- VPSS: input %ux%u --\n", w, h);
		if (vpss_set_vi_attr(w, h) < 0)
			goto fail_vpss;

		/* Channel 0 may be larger than the input: VPSS can upscale, and
		 * that is exactly how stock works (input 1920x1080, channel 2560x1440). */
		c0w = chn0_w ? chn0_w : w;
		c0h = chn0_h ? chn0_h : h;

		printf("\n-- VPSS: channel %u, %ux%u%s --\n", VPSS_CHN, c0w, c0h,
		       (c0w != w || c0h != h) ? " (upscale)" : "");

		/* The order below is taken from the stock trace (steps 15-25) and differs
		 * from our previous one in three points at once.
		 *
		 * First: enable is done ONCE and BEFORE configuring the channels, not
		 * once per channel after set_chn_attr. It enables the whole
		 * pipeline, not a channel.
		 *
		 * Second: right after it, set_ldc_cfg with the INPUT geometry —
		 * the driver checks the width against [dev+0x140], where the frame size before
		 * upscaling is, and answers "need:[20~1920]" to 2560.
		 *
		 * Third, and most important: each channel is configured with a TRIPLE
		 * set_chn_attr -> open_chn -> set_vomode, not a pair. The third
		 * command (nr=164, vpu_usr_set_vomode 0x12380) is not a "video output
		 * mode", as one might think from the name: it calls
		 * vpu_set_chn_size_and_vomode (0x11658), and that calls
		 * vpu_set_chn_output (0x13308) and vpu_loopbuf_init_cfg
		 * (0x18954). That is, it is exactly here that the channel output
		 * and its ring buffer are configured. With us they were not configured at all:
		 * memory for the channels was allocated, but the ring stayed empty. */
		if (vpss_enable(VPSS_CHN) < 0)
			goto fail_vpss;
		vpss_set_ldc_off(w, h);
		if (vpss_set_chn_attr(VPSS_CHN, c0w, c0h) < 0)
			goto fail_vpss;
		if (vpss_open_chn(VPSS_CHN) < 0)
			goto fail_vpss;
		vpss_up = 1;
		/* SCAN mode = 1. The name table is in .rodata of isp.ko at
		 * 0x1aac0, stride 10 bytes: BLK, SCAN, TILE192, TILE224, TILE256,
		 * RGB888, YUYV. Agrees with the checks cmp #1 and cmp #5 in
		 * vpu_set_chn_size_and_vomode. Stock keeps SCAN on channels 0 and 1,
		 * RGB888 on channel 2 — visible in its /proc/driver/vpu. */
		vpss_set_vo_mode(VPSS_CHN, VPSS_VO_SCAN);


		/* --all-chn: configure two more channels, like stock.
		 *
		 * Why. Comparing our /proc/driver/vpu with the stock one gave the
		 * only substantial discrepancy: in stock all three
		 * channels are initialised, with us channels 1 and 2 are marked
		 * "PARAM INFO: NOT INIT". Memory for them is allocated (the addresses are
		 * in the report, vpss_init_mem allocates them), but the geometry is not
		 * set. The sign of being configured is field [channel+0x284], it
		 * is set by vpu_set_chn_attr (isp.ko 0x11e5c), i.e. the command
		 * VPSS_SET_CHN_ATTR, which we send only to the zero channel.
		 *
		 * The geometry is taken from the report of a working stock:
		 *   channel 1 — 704x576  SCAN,    25 fps (second stream);
		 *   channel 2 — 512x288  RGB888,   5 fps (detector input).
		 * The output mode of channel 2 in stock is RGB888, but we don't call vpss_set_vo_mode
		 * here: we check exactly one thing — whether the channel
		 * initialisation itself affects the frame stall. Extra commands
		 * would blur the answer.
		 *
		 * Hypothesis being tested: ISPP stalls because there is nobody to take
		 * the frame from all outputs at once. If it is right, PIC_END
		 * will stop freezing at two. */
		if (all_chn) {
			static const struct {
				unsigned chn;
				uint32_t w, h, mode;
			} extra[] = {
				{ 1, 704, 576, VPSS_VO_SCAN },
				{ 2, 512, 288, VPSS_VO_RGB888 },
			};

			for (unsigned i = 0; i < 2; i++) {
				printf("\n-- VPSS: channel %u (%ux%u) --\n",
				       extra[i].chn, extra[i].w, extra[i].h);
				if (vpss_set_chn_attr(extra[i].chn, extra[i].w,
						      extra[i].h) < 0)
					goto fail_vpss;
				if (vpss_open_chn(extra[i].chn) < 0)
					goto fail_vpss;
				/* The whole triple, together with configuring the output
				 * and the ring: without the third command the channel is open,
				 * but has nowhere to write. */
				vpss_set_vo_mode(extra[i].chn, extra[i].mode);
			}
		}
	}

	/* Frame consumers BEFORE the pipeline start, as in stock: in its trace
	 * fh_media_open/hhe_open/jpeg_open/bgm_open come before frames
	 * start flowing. Without them vpu_check_idle has nobody to ask about
	 * releasing the buffer (media_object_is_buf_used walks an empty
	 * consumer list), the frame is not taken and the pipeline falls into
	 * overflow. */
	if (!no_consumers)
		media_consumers_open();
	else
		puts("\n--no-consumers: not opening the frame consumers");

	/* The encoder goes AFTER media_consumers_open(), and the order here is verified
	 * by measurement, not derived from general considerations.
	 *
	 * Measured on a clean system, in one run, with two orders:
	 *   enc first, without media_process -> open gives EPERM, and in
	 *     dmesg there is NOT a single "ENC HW IRQ" line, i.e. the refusal happens
	 *     not even inside hhe_open;
	 *   media_process, then enc          -> both open.
	 * The stock application keeps /dev/media_process open, so the
	 * encoder always opens for it; as soon as stock was killed and we tried on a
	 * bare system — EPERM. /dev/media_process brings up the common layer that
	 * fh_veu_register_interrupt depends on: it sends the coprocessor
	 * command 0x00144307 (vbus_mesg_write), and without this layer it gets
	 * 0x8042FFD4, which hhe_open turns into -1 = EPERM.
	 *
	 * This is the reverse of the rule recorded in project memory under the name
	 * st426-venc-device-order ("media_process only after configuring the
	 * encoder"). The rule holds for the IOCTL ORDER: media_process opened
	 * between SET_SYS_ADDR and channel setup broke SET_CHN_CONFIG. For
	 * open() itself the order must be the reverse. Here media_consumers
	 * opens media_process once at the start and holds it to the end, so
	 * the open does not fall inside the encoder setup. */
	/* The stock sequence before starting the stream, taken from the trace:
	 *
	 *   ... opening channels, nr=164 after each ...
	 *   nr=120  set_frm_ctrl_cfg
	 *   nr=107  get_vi_attr   -> AS A SIDE EFFECT vpu_unfreeze_video
	 *   nr=165  -> vpu_disable(0)
	 *   nr=107  get_vi_attr   -> AS A SIDE EFFECT vpu_unfreeze_video once more
	 *   ... and only then frames flow
	 *
	 * The unfreezing here is no accident: while flag [group+0x318] is
	 * set, the PIC_START branch (isp.ko 0x129e4) does not update the current
	 * buffer index. Only vpu_unfreeze_video clears the flag, and it is
	 * called as a side effect of reading the input attributes. */
	if (vpss_up) {
		uint32_t vi[3] = { 0, 0, 0 };

		/* nr=120, the twenty-sixth ioctl of stock: comes after
		 * all channels are configured, and before the first read of the input attributes.
		 * The second word is zero in stock; what it means can't be seen from the code of
		 * vpu_set_frm_ctrl_cfg (0x15a74) — only the channel number
		 * and the value bounds are checked there. */
		/* 25 frames per second — exactly what MIPI shows.
		 * The driver rejects zeros: the upper bound of the numerator is computed
		 * as 600 * denominator. */
		if (!no_frm_ctrl)
			vpss_set_frm_ctrl(VPSS_CHN, 25, 1);
		else
			puts("VPSS: frame rate limiter not enabled");
		/* The read (nr=164) is only now: with [channel+0x284] == 0 branch
		 * 0x15dfc answers with refusal 0x80094008, and the field is set only
		 * after the channel geometry is set. Previously the call stood
		 * right after open_chn and therefore always failed. */
		{
			uint32_t fc[2] = { VPSS_CHN, 0 };

			if (vpss_get_frm_ctrl(fc) == 0)
				printf("VPSS: frame rate of channel %u = %u/%u\n",
				       VPSS_CHN, fc[1] & 0xffff, fc[1] >> 16);
		}
		vpss_get_vi_attr(vi);
		/* nr=165. The previous analysis took this command for "switch everything off":
		 * branch 0xac04, where the comparison leads, turned out to be refusal
		 * 0x80094087, not a handler. The real vpu_disable lies
		 * at 0xac10 and answers nr=114. Here it is vpu_open_ycmean
		 * (0xf428) — it sets [group+0x248], without which nr=128
		 * (reading the mean brightness) refuses. Stock sends this
		 * pair in exactly this order: 107, 165, 107. */
		vpss_open_ycmean();
		if (vpss_get_vi_attr(vi) == 0)
			printf("VPSS: video unfrozen (input %ux%u)\n",
			       vi[0], vi[1]);
	}

	if (use_venc && no_consumers) {
		fputs("\n--venc is incompatible with --no-consumers: the encoder will not open"
		      " without /dev/media_process\n", stderr);
		use_venc = 0;
	}
	if (use_venc) {
		printf("\n-- H.264 encoder --\n");
		/* The encoder encodes what the VPSS channel delivers, not the ISP input:
		 * with upscaling these are different sizes. */
		struct venc_cfg vc = { .chn = 0, .w = c0w ? c0w : ISP_W,
				       .h = c0h ? c0h : ISP_H, .fps = 25,
				       .gop = 50, .kbps = kbps, .profile = 77 };

		if (venc_up(&vc) < 0
		    || venc_start(media_consumers_fd(MEDIA_CONS_MEDIA),
				  VPSS_CHN) < 0) {
			fputs("the encoder did not start, stopping here\n", stderr);
			media_consumers_close();
			goto fail_vpss;
		}
	}

	printf("\n-- pipeline start --\n");
	if (isp_core_start() < 0) {
		venc_down();
		close(ispfd);
		media_consumers_close();
		isp_sensor_down();
		isp_core_close();
		return 1;
	}

	/* The stream from the sensor comes last, onto an already running pipeline.
	 * --no-kick: the pipeline is up but we don't start the stream. Needed to
	 * separate overflow from frame arrival. */
	if (no_kick || no_sensor) {
		printf("\n%s: not starting the stream, the pipeline runs idle\n",
		       no_sensor ? "--no-sensor" : "--no-kick");
		goto after_kick;
	}
	printf("\n-- sensor stream --\n");
	if (isp_sensor_kick() < 0) {
		venc_down();
		close(ispfd);
		media_consumers_close();
		isp_sensor_down();
		isp_core_close();
		return 1;
	}

after_kick:
	/* Two seconds: at 25 fps this is enough for the counters to move noticeably
	 * forward, and too little for anything to overflow. */
	sleep(2);

	struct isp_counters after = read_counters();
	print_counters("\ncounters after", &after);

	if (before.ok && after.ok) {
		long d_ipf = after.ipf_start - before.ipf_start;
		long d_ispp = after.ispp_start - before.ispp_start;
		printf("\nincrease over 2 s: IPF %+ld, ISPP %+ld\n", d_ipf, d_ispp);
		if (d_ipf > 0 || d_ispp > 0)
			printf("ISP IS COUNTING FRAMES: the input is alive\n");
		else
			printf("no frames: the ISP is set up, but no picture reaches it"
			       " (expected without the sensor: viprobe brings it up)\n");
	}

	printf("\n-- final registers --\n");
	dump_regs();

	if (hold) {
		printf("\n--hold %d: keeping the stream running, watch from outside\n", hold);
		fflush(stdout);

		/* While a frame is not taken, its buffer is occupied, and the hardware has nowhere
		 * to write the next one: the input overflows, the driver resets the ISP.
		 * So during the hold we don't just sleep but read frames out —
		 * which is exactly what stock does in its capture thread. */
		if (vpss_up && !no_grab) {
			unsigned got = 0, failed = 0, runs = 0, run_err = 0;
			unsigned rearms = 0;
			FILE *h264 = NULL;
			unsigned vf = 0, vkey = 0, vbytes = 0;
			uint64_t vpts0 = 0, vpts = 0;

			if (h264_path && !(h264 = fopen(h264_path, "wb")))
				perror(h264_path);
			unsigned ae_on = 0, ae_acts = 0;
			unsigned last_frame_luma = 0;
			time_t end = time(NULL) + hold;

			/* Auto exposure. A step is not made on every turn:
			 * the measurement lags behind the action by a frame or two, and
			 * frequent steps cause oscillation instead of convergence. */
			if (use_ae && isp_ae_init(ae_target) == 0)
				ae_on = 1;
			unsigned awb_acts = 0;
			if (use_awb)
				isp_awb_init();

			while (time(NULL) < end) {
				struct vpss_frame fr;
				int idx;

				/* A turn of the ISP duty cycle: it rotates the
				 * triple buffer rings. We do it BEFORE
				 * waiting for a frame, otherwise there is nothing to wait for. */
				if (!no_run) {
					if (isp_core_run_once(ispfd) == 0)
						runs++;
					else if (++run_err > 3)
						no_run = 1;
				}

				/* Resending ARM_VI, if asked. */
				if (rearm && (failed + got) % rearm == 0) {
					if (isp_sensor_arm(ispfd) == 0)
						rearms++;
				}

				/* Encoder stream. We take all the frames that have accumulated:
				 * venc_get waits by itself, so we call it once
				 * per turn. We take the frame from the VPSS channel here
				 * too — it does not disturb the encoder: the driver asks both
				 * whether the buffer is busy. */
				if (kbps2 && time(NULL) >= end - hold / 2) {
					printf("h264: bitrate on the fly -> %u: %s\n", kbps2,
					       venc_set_bitrate(kbps2) ? "rejected" : "accepted");
					kbps2 = 0;
				}
				if (use_venc) {
					struct venc_stream vs;

					if (venc_get(&vs) == 1) {
						unsigned k;

						if (vf < 3)
							printf("h264: frame %u: type %u, NAL %u,"
							       " %u B, pts %llu\n",
							       vf, vs.type, vs.nnal, vs.len,
							       (unsigned long long)vs.pts_us);
						for (k = 0; k < vs.nnal; k++) {
							if (vf < 3)
								printf("  NAL %u: %p, %u B\n",
								       vs.nal[k].type,
								       (const void *)vs.nal[k].data,
								       vs.nal[k].len);
							if (h264)
								fwrite(vs.nal[k].data, 1,
								       vs.nal[k].len, h264);
						}
						if (!vf)
							vpts0 = vs.pts_us;
						vpts = vs.pts_us;
						vf++;
						vkey += vs.key;
						vbytes += vs.len;
						venc_release(&vs);
					}
				}

				/* We wait briefly: otherwise the duty cycle idles
				 * for a whole second on every turn. */
				idx = vpss_get_frame(VPSS_CHN, 60, &fr);

				/* A controller step every 8 turns. */
				if (ae_on && (runs % 8) == 0) {
					struct isp_ae_info ai;

					if (isp_ae_step(&ai) > 0) {
						ae_acts++;
						/* Brightness of the frame ITSELF — to
						 * see whether the output follows the
						 * statistics. Computed over the same
						 * Y plane that VPSS delivers. */
						printf("ae: luma %3u -> target %3u,"
						       " exposure %4u, gain %4u,"
						       " frame %3u\n",
						       ai.luma, ai.target,
						       ai.intt, ai.gain,
						       last_frame_luma);
					}
				}

				/* White balance goes between exposure steps: it does not touch
				 * the sensor, it writes only ISP registers. */
				if (use_awb && (runs % 8) == 4) {
					struct isp_awb_info wi;

					if (isp_awb_step(&wi) > 0) {
						awb_acts++;
						printf("awb: R %4u, B %4u (512 = x1),"
						       " gray cells %u\n",
						       wi.r_gain, wi.b_gain, wi.cells);
					}
				}

				if (idx < 0) {
					if (++failed <= 3)
						puts("no frame within 60 ms");
					/* There used to be an exit on failed > 200 here.
					 * It fired after ~12 s and cut the experiment off
					 * BEFORE the end of the hold, and then the probe
					 * stopped the sensor — which is why the result
					 * came out the same (401/2) with --hold 20,
					 * 30 and 50, and this was easy to take for
					 * a stall of the pipeline itself. Now the limit
					 * is set only by the hold time. */
					continue;
				}
				/* Frame brightness — to check against the statistics.
				 * We take a sparse sample (every 997th pixel,
				 * the number is prime so as not to hit the line stride):
				 * a full pass over 2 MiB on every turn would
				 * eat the whole duty cycle. */
				if (ae_on && (got % 8) == 0) {
					int mf = open("/dev/mem", O_RDONLY | O_SYNC);

					if (mf >= 0) {
						size_t len = (size_t)fr.width * fr.height;
						const unsigned char *p8 =
							mmap(NULL, len, PROT_READ,
							     MAP_SHARED, mf, fr.paddr);

						if (p8 != MAP_FAILED) {
							unsigned long acc = 0;
							unsigned n = 0;
							size_t k;

							for (k = 0; k < len; k += 997) {
								acc += p8[k];
								n++;
							}
							if (n)
								last_frame_luma =
									(unsigned)(acc / n);
							munmap((void *)p8, len);
						}
						close(mf);
					}
				}

				if (got == 0) {
					printf("first frame: %ux%u, buffer %u, "
					       "Y 0x%08x, UV 0x%08x, "
					       "planes %u, format %u\n",
					       fr.width, fr.height, fr.index,
					       fr.paddr, fr.paddr_c,
					       fr.planes, fr.format);
					/* Frame snapshot: we read Y and UV directly from
					 * physical memory via /dev/mem.
					 * We do it BEFORE unlocking — while
					 * the buffer is ours, the hardware does not touch it
					 * and the picture won't tear. */
					if (dump_path)
						dump_frame(dump_path, &fr);
				} else if (dump_every && got % dump_every == 0) {
					/* A series of snapshots in ONE run. Needed
					 * to change sensor registers from outside
					 * (snsregs w ...) right during the stream and
					 * compare frames before and after. Restarting
					 * the probe won't do for this: it
					 * reinitialises the whole ISP, and then
					 * it is impossible to say what had the effect —
					 * the new register or the new setup. */
					char path[256];
					snprintf(path, sizeof(path), "%s.%u",
						 dump_path ? dump_path : "/tmp/frame",
						 got);
					dump_frame(path, &fr);
					printf("snapshot %u -> %s\n", got, path);
					fflush(stdout);
				}
				got++;
				vpss_release_frame(VPSS_CHN, fr.index);
			}
			if (use_venc)
				printf("h264: frames %u (key frames %u), %u B,"
				       " %.2f s by PTS, %.1f kbit/s\n",
				       vf, vkey, vbytes, (vpts - vpts0) / 1e6,
				       vpts > vpts0 ? vbytes * 8000.0 / (vpts - vpts0) : 0);
			if (h264 && fclose(h264))
				perror(h264_path);
			printf("frames taken: %u, timed out: %u, "
			       "work loop iterations: %u, "
			       "ARM_VI resends: %u\n",
			       got, failed, runs, rearms);
			if (use_awb) {
				struct isp_awb_info wi = { 0 };

				isp_awb_step(&wi);
				printf("awb: result: R %u, B %u, gray cells %u, "
				       "adjustments %u\n",
				       wi.r_gain, wi.b_gain, wi.cells, awb_acts);
			}
			if (ae_on) {
				struct isp_ae_info ai;

				if (isp_ae_step(&ai) >= 0)
					printf("ae: result: luma %u with target %u, "
					       "exposure %u, gain %u/64, "
					       "adjustments %u\n",
					       ai.luma, ai.target, ai.intt,
					       ai.gain, ae_acts);
				isp_ae_close();
			}
		} else {
			sleep(hold);
		}

		struct isp_counters late = read_counters();
		print_counters("counters at the end of the hold", &late);
	}

	venc_stop();
	if (vpss_up) {
		if (all_chn) {
			vpss_chn_down(2);
			vpss_chn_down(1);
		}
		vpss_chn_down(VPSS_CHN);
	}
	vpss_close();
	/* media_process only after /dev/isp, otherwise the VPU interrupt walks over
	 * freed memory and crashes the kernel (media_consumers.c). */
	venc_down();
	close(ispfd);
	media_consumers_close();
	isp_sensor_down();
	isp_core_close();
	return 0;

fail_vpss:
	vpss_close();
fail_vpss_open:
	venc_down();
	close(ispfd);
	media_consumers_close();
	isp_sensor_down();
	isp_core_close();
	return 1;
}
