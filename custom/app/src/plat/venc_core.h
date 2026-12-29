/* H.264 encoder on /dev/enc — see venc_core.c */
#ifndef VENC_CORE_H
#define VENC_CORE_H

#include <stdint.h>

struct venc_cfg {
	unsigned chn;
	uint32_t w, h;
	unsigned fps, gop, kbps;	/* gop — in frames */
	unsigned profile;		/* 66 baseline, 77 main, 100 high */
};

/* This many entries fit into the driver reply (416 bytes). */
#define VENC_MAX_NAL 20u

struct venc_nal {
	unsigned type;			/* nal_unit_type: 7 SPS, 8 PPS, 5 IDR, 1 P */
	const uint8_t *data;		/* with the Annex-B start code */
	unsigned len;
};

struct venc_stream {
	unsigned chn, type, len, nnal;
	int key;
	uint64_t pts_us;
	struct venc_nal nal[VENC_MAX_NAL];
};

/* Memory, channel, bitrate. /dev/media_process is already open by this point. */
int  venc_up(const struct venc_cfg *c);
/* Bind the VPSS channel and start reception. mpfd is the open /dev/media_process. */
int  venc_start(int mpfd, unsigned vpss_chn);
/* 1 — frame, 0 — none yet, -1 — failure. Return the received frame with venc_release. */
int  venc_get(struct venc_stream *out);
void venc_release(const struct venc_stream *s);
int  venc_request_idr(void);
int  venc_set_bitrate(unsigned kbps);
void venc_stop(void);
void venc_down(void);

#endif /* VENC_CORE_H */
