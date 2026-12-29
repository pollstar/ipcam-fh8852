/* JPEG snapshots: a channel on /dev/jpeg, binding and stream on /dev/media_process.
 *
 * Numbers and layouts were checked against jpeg_ioctrl (jpeg.ko) and the stock _JPEG_* / p_snapshot_get_data (ipcam).
 *
 * HOW A SNAPSHOT WORKS. The JPEG channel is registered as a receiver with a limit of "one frame" (jpeg_set_chn_cfg,
 * the second word of media_object_register), and media_object_send skips it after the first accepted frame. So
 * one binding to a VPSS channel is exactly one snapshot, and a new binding resets the count. The H.264 encoder on the same VPSS
 * channel is in the same receiver list and notices nothing.
 *
 * The driver holds a finished snapshot until RELEASE: while it is not returned, following frames are dropped.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>

#include "jpeg_core.h"

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

/* /dev/jpeg commands. The first word of all of them except SET_CFG is the channel type: 1 snapshots, 2 MJPEG. */
#define JPG_CREATE_CHN  0xc0184a00u	/* 24 b: {type, phys, virt, size, w, h}   */
#define JPG_DESTROY_CHN 0xc0184a01u	/* 24 b: {type, <channel memory>}         */
#define JPG_QUERY_MEM   0xc0104a02u	/* 16 b: {type, w, h, <how much>}         */
#define JPG_SET_CFG     0xc0104a03u	/* 16 b: {QP, 1, rate, rotation}          */
#define JPG_RELEASE     0xc0044a10u	/* 4 b:  {type}                           */
#define JPG_TYPE 1u

/* /dev/media_process commands. */
#define MP_BIND             0xc0104d00u	/* {src, chn, dst, chn}                   */
#define MP_UNBIND_SRC       0xc0084d02u	/* {dst, chn}: unbind a receiver from the source. Do NOT confuse with 0x4d01:
					 * that one removes ALL receivers from the source, H.264 included */
#define MP_GET_STREAM_BLOCK 0xc1a04d06u	/* 416 b: waits up to 100 kernel ticks    */
#define MP_OBJ_VPU 2u
#define MP_OBJ_JPEG 5u			/* media_object_create(5, 2) in jpeg_sys_init */
#define STREAM_JPEG 1u

/* Output rate: jpeg_rate[4] from the SDK, this is the step stock takes. */
#define JPEG_RATE 112u
/* Extra on top of what the driver asks (1 MiB for 1080p): a noisy night frame at quality 99 did not fit there.
 * A frame larger than the buffer is returned empty by the driver. */
#define JPEG_EXTRA (1536u << 10)
#define JPEG_WAITS 2			/* waits of ~1 s each */

/* The driver's QP is a percentage of the standard quantisation table (QTable in jpeg.ko, 0..98): 1 is the best quality, 98
 * the worst, stock has 50. The usual quality is converted by the libjpeg formula; the hardware can't go coarser than 51. */
#define JPEG_QP_MAX 98u
static unsigned qp_of(unsigned quality)
{
	unsigned qp = quality >= 100 ? 1 : 200 - 2 * quality;

	return qp > JPEG_QP_MAX ? JPEG_QP_MAX : qp;
}

static int jpg_fd = -1;			/* not ours: media_consumers holds it */

static int jpg_cmd(unsigned long cmd, void *arg, const char *what)
{
	int rc = ioctl(jpg_fd, cmd, arg);

	if (rc != 0) {
		fprintf(stderr, "jpeg: %s: rc=0x%08x\n", what, (unsigned)rc);
		return -1;
	}
	return 0;
}

int jpeg_up(int jpgfd, unsigned w, unsigned h)
{
	uint32_t pool[3] = { 0, 0, 0 };
	uint32_t q[4] = { JPG_TYPE, w, h, 0 };

	if (jpgfd < 0 || jpg_fd >= 0)
		return -1;
	jpg_fd = jpgfd;
	if (jpg_cmd(JPG_QUERY_MEM, q, "QUERY_MEM") != 0)
		goto fail;
	q[3] += JPEG_EXTRA;
	if (buffer_malloc_withname(pool, q[3], 8, "jpeg-ch") != 0 || pool[0] == 0) {
		fprintf(stderr, "jpeg: failed to allocate channel memory (%u B)\n", q[3]);
		goto fail;
	}
	{
		uint32_t c[6] = { JPG_TYPE, pool[0], pool[1], q[3], w, h };

		if (jpg_cmd(JPG_CREATE_CHN, c, "CREATE_CHN") != 0)
			goto fail;
	}
	return 0;
fail:
	jpg_fd = -1;
	return -1;
}

void jpeg_release(void)
{
	uint32_t type = JPG_TYPE;

	if (jpg_fd >= 0)
		jpg_cmd(JPG_RELEASE, &type, "RELEASE");
}

/* Words of the GET_STREAM answer: [2] type, [3] width, [4] height (rounded to 16; in the JPEG itself it is correct), [5] physical address, [6] ours, [7] length, [8..9] PTS. */
int jpeg_shot(int mpfd, unsigned vpss_chn, unsigned quality, struct jpeg_frame *out)
{
	uint32_t cfg[4] = { qp_of(quality), 1, JPEG_RATE, 0 };
	uint32_t bind[4] = { MP_OBJ_VPU, vpss_chn, MP_OBJ_JPEG, 0 };
	uint32_t unbind[2] = { MP_OBJ_JPEG, 0 };
	uint32_t type = JPG_TYPE;
	uint32_t a[104];
	int i, rc = -1;

	if (jpg_fd < 0)
		return -1;
	ioctl(jpg_fd, JPG_RELEASE, &type);	/* a late snapshot of the previous attempt; usually there is none, and that is a refusal */
	if (jpg_cmd(JPG_SET_CFG, cfg, "SET_CFG") != 0)
		return -1;
	rc = ioctl(mpfd, MP_BIND, bind);
	if (rc != 0) {
		fprintf(stderr, "jpeg: binding to VPSS %u: rc=0x%08x\n", vpss_chn, (unsigned)rc);
		return -1;
	}
	for (i = 0; i < JPEG_WAITS; i++) {
		memset(a, 0, sizeof a);
		a[0] = STREAM_JPEG;
		rc = ioctl(mpfd, MP_GET_STREAM_BLOCK, a);
		if (rc == 0)
			break;
	}
	ioctl(mpfd, MP_UNBIND_SRC, unbind);
	if (rc != 0) {
		fprintf(stderr, "jpeg: no snapshot: rc=0x%08x errno=%d\n", (unsigned)rc, rc == -1 ? errno : 0);
		return -1;
	}
	out->data = (const uint8_t *)(uintptr_t)a[6];
	out->len = a[7];
	if (out->len == 0) {
		jpeg_release();
		return 1;
	}
	if (!out->data || out->len < 4 || out->data[0] != 0xff || out->data[1] != 0xd8) {
		fprintf(stderr, "jpeg: corrupt snapshot: %u B\n", out->len);
		jpeg_release();
		return -1;
	}
	return 0;
}

void jpeg_down(void)
{
	uint32_t c[6] = { JPG_TYPE };

	if (jpg_fd >= 0)
		jpg_cmd(JPG_DESTROY_CHN, c, "DESTROY_CHN");
	jpg_fd = -1;
}
