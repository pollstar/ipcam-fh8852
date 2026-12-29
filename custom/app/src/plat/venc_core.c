/* H.264 encoder: setup on /dev/enc, binding and stream on /dev/media_process.
 *
 * WHY THE ISP PROBE NEEDS THIS. Trace comparison showed that stock has
 * ring buffer events in the middle of each frame (LP_WRSET,
 * LP_DROP), of which we have none at all, and frames stall after the first
 * two to six. Analysis showed where these events come from:
 *
 *   vpu_handle_loopbuf_irq (isp.ko 0x291d0), on a status bit, calls
 *   vpu_send_loopbuf2veu — "hand the frame to the encoder";
 *   and it is called by vpu_loopbuf_veu_irq (0x192c8) and vpu_loopbuf_jpg_irq
 *   (0x192f0) — both are exported and called FROM enc.ko, which has
 *   the paired hhe_loopbuf_start/end/reset/drop.
 *
 * That is, the frame flow rests on a closed loop "ISP -> ring
 * buffer -> encoder -> interrupt back to the VPU". Having processed a frame, the encoder
 * signals by interrupt that it is ready to take the next one. Until the encoder is
 * set up and started, the loop is open.
 *
 * HYPOTHESIS UNDER TEST: if this is the matter, after starting the encoder the
 * ISPP PIC_END counter will stop freezing at single digits, and LP_* will appear
 * in the trace. If frames stall anyway, the hypothesis is wrong, and that is
 * an answer too.
 *
 * WHERE THE SEQUENCE COMES FROM. All of it is already debugged on this very
 * camera by the firstframe.c probe: command numbers, structure layouts and
 * allowed field values are verified by our own call, not taken from
 * tables. This is the same code, moved into a module so that
 * ispown can use it too. Details of the pitfalls are in the comments below and
 * in firstframe.c.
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

/* /dev/enc commands. The size is baked into the number: (cmd>>16)&0x3fff.
 *
 * A TRAP that cost a whole attempt: the heuristic table
 * doc/fh_ioctl.txt gives number 0xc0045401 (4 bytes) for nr=1, while
 * the real GET_SYS_SIZE is 0xc0085401 (8 bytes). Because of this one
 * digit the pipeline looked "incompatible in MPP versions" until the number was
 * checked against the code of the calling function. The numbers below are verified by a call. */
#define ENC_SET_SYS_ADDR   0xc00c5400u	/* 12 B: {phys, 0, size}                     */
#define ENC_GET_SYS_SIZE   0xc0085401u	/* 8 B:  {size, cached} <- how much needed   */
#define ENC_QUERY_CHN_MEM  0xc0145402u	/* 20 B: {chan, <out>, w, h, codec}          */
#define ENC_CREATE_CHN     0xc01c5403u	/* 28 B: {chan, phys, virt, size, w, h, cdc} */
#define ENC_SET_CHN_CONFIG 0xc0485405u	/* 72 B: the channel won't encode without it */
#define ENC_SET_RC_ATTR    0xc06c540cu	/* 108 B: channel + 26 bitrate words         */
#define ENC_CHANGE_RC      0xc02c540eu	/* 44 B: channel + 10 words, without a stop  */
#define ENC_START_RECV     0xc0045407u	/* 4 B:  &chan — start receiving pictures    */
#define ENC_STOP_RECV      0xc0045408u	/* 4 B:  &chan — waits for idle, up to 100ms */
#define ENC_RELEASE_STREAM 0xc004540au	/* 4 B:  &chan — drop the queue head         */
#define ENC_REQUEST_IDR    0xc004540bu	/* 4 B:  &chan — next frame is a keyframe    */

/* /dev/media_process commands. Numbers and layouts are checked twice: against the stock
 * FH_SYS_BindVpu2Enc / FH_VENC_GetStream_Block / _VENC_HandleStream and against
 * media_ioctl in media_process.ko. */
#define MP_BIND             0xc0104d00u	/* 16 B: {src, chn, dst, chn}                */
#define MP_UNBIND_DST       0xc0084d01u	/* 8 B:  {dst, chn}                          */
#define MP_GET_STREAM_BLOCK 0xc1a04d06u	/* 416 B: waits up to 100 kernel ticks       */

/* Common to setup and bitrate change on the fly. */
#define VENC_QP_MIN 10u
#define VENC_QP_MAX 50u
#define VENC_I_PROP 5u
#define VENC_P_PROP 1u
#define VENC_MAXRATE_PCT 200u		/* the driver requires 110..800 */

#define MP_OBJ_VPU 2u			/* source: VPSS channel */
#define MP_OBJ_ENC 4u			/* destination: hhe_set_chn_config
					 * registers the channel under this number */
#define STREAM_H264 4u			/* stream type mask in GET_STREAM */

#define MPP_NO_STREAM 0x81014084u	/* queue is empty */

/* codec in driver structures: 0 = H.264, 1 = H.265. This is NOT the enc_type
 * mask (0x14/0x28) — that one lives a level higher, in the library. */
#define CODEC_H264 0u

static int enc_fd = -1;
static int mp_fd = -1;		/* not ours: media_process holds media_consumers */
static int chn_ready = -1;	/* number of the configured channel or -1 */
static unsigned fps_cur;
static int chn_started;		/* picture reception is started */
static int chn_bound;		/* channel is bound to VPSS */

/* MPP codes are returned straight from ioctl, and errno is not set:
 * strerror prints nonsense for them (0x8009400a looks like EINVAL).
 * So we decode the top byte ourselves. */
static const char *mpp_who(int rc)
{
	switch (((unsigned)rc >> 24) & 0xff) {
	case 0x80: return "MPP/ISP";
	case 0x81: return "driver";
	case 0xa0:
	case 0xa1: return "library";
	default:   return "?";
	}
}

static int enc_cmd(unsigned long cmd, void *arg, const char *what)
{
	int rc = ioctl(enc_fd, cmd, arg);

	if (rc != 0) {
		fprintf(stderr, "encoder: %s (0x%08lx): rc=0x%08x (%s)\n",
			what, cmd, (unsigned)rc, mpp_who(rc));
		return -1;
	}
	return 0;
}

/* How much memory a channel needs for a given frame. The answer comes in the
 * SECOND word of the structure. Computed BEFORE the channel is created, so
 * it is safe to ask. */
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

/* Brings up the encoder: system memory, channel, setup. Start is venc_start.
 *
 * ORDER. There are two different things here, and they are easy to confuse.
 *
 * 1. OPENING. /dev/media_process must be opened BEFORE /dev/enc.
 *    Measured on a clean system, one run, two orders:
 *    enc first -> open gives EPERM, and dmesg has NOT a single
 *    "ENC HW IRQ" line (the refusal does not even reach hhe_open); first
 *    media_process -> both open. The reason: hhe_open calls
 *    fh_veu_register_interrupt, which sends the coprocessor command
 *    0x00144307 via vbus_mesg_write, and without the common layer of
 *    media_process gets 0x8042FFD4, and hhe_open returns -1,
 *    which the kernel passes on as EPERM. Stock keeps media_process open
 *    all the time, so its encoder opens without trouble.
 *
 * 2. SETUP. media_process must not be opened INSIDE the encoder
 *    setup: between SET_SYS_ADDR and channel setup this breaks
 *    SET_CHN_CONFIG with code 0x81014102. That is what the rule in the
 *    project memory (st426-venc-device-order) is about, and it concerns ioctl,
 *    not open.
 *
 * The two are easily reconciled: media_process is opened once
 * before venc_up() and held until the end of work.
 *
 * Returns 0 on success. */
int venc_up(const struct venc_cfg *c)
{
	const unsigned chn = c->chn;
	const uint32_t w = c->w, h = c->h;
	uint32_t sys[2] = { 0, 0 };
	uint32_t pool[3] = { 0, 0, 0 };
	uint32_t need;

	if (enc_fd >= 0) {
		fputs("encoder: already running\n", stderr);
		return -1;
	}

	enc_fd = open("/dev/enc", O_RDWR);
	if (enc_fd < 0) {
		fprintf(stderr, "encoder: failed to open /dev/enc: %s"
			" (is enc.ko loaded?)\n", strerror(errno));
		return -1;
	}

	/* 1. Encoder system memory. These are the same three steps that the
	 * vendor _VENC_SysInit does, but with the correct ioctl number: its
	 * own call (2021 build) sends GET_SYS_SIZE with four
	 * bytes while the driver expects eight, which makes FH_SYS_Init_Post give
	 * 0x81024087 and write to dmesg "[VENC]hhe_sys_init:
	 * [INVALID_PARAM]sys-mem=null". The driver itself is fine. */
	if (enc_cmd(ENC_GET_SYS_SIZE, sys, "GET_SYS_SIZE") != 0)
		goto fail;
	printf("encoder: the system needs %u B (%.2f MiB), cached=%u\n",
	       sys[0], sys[0] / 1048576.0, sys[1]);
	if (sys[0] == 0) {
		fputs("encoder: the driver asks for 0 B, rejected\n", stderr);
		goto fail;
	}

	if (buffer_malloc_withname(pool, sys[0], 8, "venc-sys") != 0
	    || pool[0] == 0) {
		fprintf(stderr, "encoder: failed to allocate system memory (%u B)\n",
			sys[0]);
		goto fail;
	}
	printf("encoder: venc-sys paddr=0x%08x vaddr=0x%08x\n", pool[0], pool[1]);

	{
		/* The second word is the pool address in our process. There used to be
		 * a zero here, and the driver accepted it: the encoder takes memory by the
		 * physical one. But it computes NAL addresses in GET_STREAM as
		 * "this word + offset in the pool", and with zero they are meaningless.
		 * Stock passes the virtual one (_VENC_SysInit, 0x33de50). */
		uint32_t arg[3] = { pool[0], pool[1], sys[0] };

		if (enc_cmd(ENC_SET_SYS_ADDR, arg, "SET_SYS_ADDR") != 0)
			goto fail;
	}

	/* 2. Channel memory and its creation. */
	need = query_chn_mem(chn, w, h);
	if (need == 0) {
		fprintf(stderr, "encoder: QUERY_CHN_MEM failed for %ux%u\n", w, h);
		goto fail;
	}
	printf("encoder: channel %u needs %u B (%.2f MiB)\n", chn, need,
	       need / 1048576.0);

	memset(pool, 0, sizeof pool);
	if (buffer_malloc_withname(pool, need, 8, "venc-ch0") != 0
	    || pool[0] == 0) {
		fprintf(stderr, "encoder: failed to allocate channel memory (%u B)\n", need);
		goto fail;
	}
	printf("encoder: venc-ch%u paddr=0x%08x vaddr=0x%08x\n", chn, pool[0], pool[1]);

	{
		uint32_t c[7] = { chn, pool[0], pool[1], need, w, h, CODEC_H264 };

		if (enc_cmd(ENC_CREATE_CHN, c, "CREATE_CHN") != 0)
			goto fail;
	}
	printf("encoder: channel %u created (%ux%u, H.264)\n", chn, w, h);

	/* 3. Channel setup, 72 bytes = 18 words. Without it the channel does not
	 * encode and cannot be bound. Field ranges were found by trying values,
	 * the names come from driver messages in dmesg (it names the field and the
	 * range itself on an invalid value):
	 *   word 1 — codec here is a MASK (4 = H.264, 8 = H.265), not 0/1
	 *            as in CREATE_CHN;
	 *   word 7 — profile is only 66/77/100 ([H264]profile(N) not
	 *             support!);
	 *   word 9, upper 16 bits — frame time, must be != 0
	 *            (driver: need:[1~65535]). */
	{
		uint32_t cfg[18];

		memset(cfg, 0, sizeof cfg);
		cfg[0] = chn;
		cfg[1] = 4;			/* H.264 mask         */
		cfg[2] = w;  cfg[3] = h;
		cfg[4] = w;  cfg[5] = h;
		cfg[6] = c->gop;		/* gop, nonzero       */
		cfg[7] = c->profile;		/* 66, 77 or 100      */
		cfg[8] = 35;			/* init qp, below 52  */
		cfg[9] = c->fps | (1u << 16);	/* fps | frame time   */
		if (enc_cmd(ENC_SET_CHN_CONFIG, cfg, "SET_CHN_CONFIG") != 0)
			goto fail;
	}

	/* 4. Bitrate, 108 bytes = 27 words. The layout is taken from hhe_rc_init (enc.ko)
	 * and matches the stock _VENC_SetRCAttr (0x33e228, CBR branch), from which
	 * the defaults at the tail also come.
	 *
	 * A MISTAKE that used to live here: "only hw_rc_type = 2 works". Type 2 is
	 * fixed QP, and hhe_rc_init returns 0 for it without checking
	 * a single field. The other types failed because of a shifted layout, not
	 * because of the type. With type 2 the stream ran at 7.4 Mbit/s with 2 requested. */
	{
		uint32_t r[27];

		memset(r, 0, sizeof r);
		r[0]  = chn;
		r[1]  = 0;			/* CBR (1 VBR, 2 fixed QP)     */
		r[5]  = 35;			/* initial QP                  */
		r[6]  = VENC_QP_MIN;		/* I: lowest, highest          */
		r[7]  = VENC_QP_MAX;
		r[8]  = VENC_QP_MIN;		/* P: the same                 */
		r[9]  = VENC_QP_MAX;
		r[10] = 8;			/* max_delay, 1..60            */
		r[12] = c->fps | (1u << 16);	/* frames | per that many sec  */
		r[13] = c->kbps * 1024;		/* bit/s, 0x4000..0x25800000   */
		r[14] = VENC_I_PROP;		/* I and P bit shares          */
		r[15] = VENC_P_PROP;
		r[17] = VENC_MAXRATE_PCT;
		r[18] = 30;
		r[19] = 34;
		r[21] = (uint32_t)-2;		/* QP offset between I and P   */
		r[23] = 32;
		r[24] = 30;
		r[25] = 2000;
		r[26] = 4000;
		if (enc_cmd(ENC_SET_RC_ATTR, r, "SET_RC_ATTR") != 0)
			goto fail;
	}
	fps_cur = c->fps;
	chn_ready = (int)chn;
	return 0;

fail:
	close(enc_fd);
	enc_fd = -1;
	return -1;
}

/* Binds a VPSS channel to an encoder channel and starts picture reception.
 *
 * The binding is the data path itself: isp.ko hands over a ready frame via
 * media_object_send, which walks the list of bound receivers and calls
 * hhe_handle_data on each. The former conclusion "media_bind only keeps records"
 * is wrong — the sender reads the very list that it fills.
 *
 * Order: SET_CHN_CONFIG (registers the receiver) -> bind -> START. */
int venc_start(int mpfd, unsigned vpss_chn)
{
	uint32_t b[4] = { MP_OBJ_VPU, vpss_chn, MP_OBJ_ENC, (uint32_t)chn_ready };
	uint32_t arg = (uint32_t)chn_ready;
	int rc;

	if (enc_fd < 0 || chn_ready < 0)
		return -1;
	rc = ioctl(mpfd, MP_BIND, b);
	if (rc != 0) {
		fprintf(stderr, "encoder: binding VPSS %u -> VENC %d: rc=0x%08x\n",
			vpss_chn, chn_ready, (unsigned)rc);
		return -1;
	}
	mp_fd = mpfd;
	chn_bound = 1;
	if (enc_cmd(ENC_START_RECV, &arg, "START_RECV_PIC") != 0)
		return -1;
	chn_started = 1;
	return 0;
}

/* Head of the queue of ready frames. 1 — there is a frame, 0 — none arrived within ~100
 * ticks, -1 — failure.
 *
 * The driver does NOT drop the frame: until venc_release a repeated call returns the same one.
 * There is one queue for all H.264 channels, the first word of the request is the type mask.
 *
 * Reply words: [3] channel, [4] number of NALs, [5] frame type (2 — IDR),
 * [6] physical address, [7] ours, [8] length, [10..11] PTS in us, from the 12th on, four
 * words per NAL: {NAL type, physical, our address, length}. */
int venc_get(struct venc_stream *out)
{
	uint32_t a[104];
	unsigned i;
	int rc;

	if (!chn_started)
		return -1;
	memset(a, 0, sizeof a);
	a[0] = STREAM_H264;
	rc = ioctl(mp_fd, MP_GET_STREAM_BLOCK, a);
	if (rc != 0) {
		/* A wait timeout comes with its own code (0x8101400a), and a
		 * wait interrupted by a signal is -1. There is no frame in either case. */
		if ((unsigned)rc == MPP_NO_STREAM || (unsigned)rc == 0x8101400au
		    || (rc == -1 && (errno == EINTR || errno == ERESTART)))
			return 0;
		fprintf(stderr, "encoder: GET_STREAM: rc=0x%08x errno=%d\n",
			(unsigned)rc, rc == -1 ? errno : 0);
		return -1;
	}
	memset(out, 0, sizeof *out);
	out->chn = a[3];
	out->nnal = a[4];
	out->key = a[5] == 2;
	out->type = a[5];
	out->len = a[8];
	out->pts_us = (uint64_t)a[11] << 32 | a[10];
	if (out->nnal > VENC_MAX_NAL) {
		fprintf(stderr, "encoder: %u NAL units in a frame, more than %u\n",
			out->nnal, VENC_MAX_NAL);
		venc_release(out);
		return -1;
	}
	for (i = 0; i < out->nnal; i++) {
		out->nal[i].type = a[12 + i * 4];
		out->nal[i].data = (const uint8_t *)(uintptr_t)a[14 + i * 4];
		out->nal[i].len = a[15 + i * 4];
	}
	return 1;
}

void venc_release(const struct venc_stream *s)
{
	uint32_t arg = s->chn;

	enc_cmd(ENC_RELEASE_STREAM, &arg, "RELEASE_STREAM");
}

int venc_request_idr(void)
{
	uint32_t arg = (uint32_t)chn_ready;

	return enc_fd < 0 ? -1 : enc_cmd(ENC_REQUEST_IDR, &arg, "REQUEST_IDR");
}

/* New bitrate on the fly. The words are per hhe_rc_change. */
int venc_set_bitrate(unsigned kbps)
{
	uint32_t r[11] = { (uint32_t)chn_ready, kbps * 1024,
			   fps_cur | (1u << 16),
			   VENC_QP_MIN, VENC_QP_MAX, VENC_QP_MIN, VENC_QP_MAX,
			   VENC_I_PROP, VENC_P_PROP, VENC_MAXRATE_PCT, 0 };

	return enc_fd < 0 ? -1 : enc_cmd(ENC_CHANGE_RC, r, "CHANGE_RC");
}

/* Stops reception and removes the binding. Call BEFORE closing the VPSS channel. */
void venc_stop(void)
{
	uint32_t arg = (uint32_t)chn_ready;
	uint32_t u[2] = { MP_OBJ_ENC, (uint32_t)chn_ready };

	if (chn_started)
		enc_cmd(ENC_STOP_RECV, &arg, "STOP_RECV_PIC");
	chn_started = 0;
	if (chn_bound && ioctl(mp_fd, MP_UNBIND_DST, u) != 0)
		fputs("encoder: failed to unbind\n", stderr);
	chn_bound = 0;
}

/* Closes the encoder. Safe to call repeatedly and without venc_up. The driver
 * frees channel memory itself when the last descriptor is closed. */
void venc_down(void)
{
	venc_stop();
	if (enc_fd >= 0) {
		close(enc_fd);
		enc_fd = -1;
	}
	chn_ready = -1;
}
