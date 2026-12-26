/* Кодер H.264 на /dev/enc — см. venc_core.c */
#ifndef VENC_CORE_H
#define VENC_CORE_H

#include <stdint.h>

struct venc_cfg {
	unsigned chn;
	uint32_t w, h;
	unsigned fps, gop, kbps;	/* gop — в кадрах */
	unsigned profile;		/* 66 baseline, 77 main, 100 high */
};

/* Столько записей помещается в ответ драйвера (416 байт). */
#define VENC_MAX_NAL 20u

struct venc_nal {
	unsigned type;			/* nal_unit_type: 7 SPS, 8 PPS, 5 IDR, 1 P */
	const uint8_t *data;		/* с начальным кодом Annex-B */
	unsigned len;
};

struct venc_stream {
	unsigned chn, type, len, nnal;
	int key;
	uint64_t pts_us;
	struct venc_nal nal[VENC_MAX_NAL];
};

/* Память, канал, битрейт. /dev/media_process к этому моменту уже открыт. */
int  venc_up(const struct venc_cfg *c);
/* Привязать канал VPSS и начать приём. mpfd — открытый /dev/media_process. */
int  venc_start(int mpfd, unsigned vpss_chn);
/* 1 — кадр, 0 — пока нет, -1 — сбой. Полученный кадр вернуть venc_release. */
int  venc_get(struct venc_stream *out);
void venc_release(const struct venc_stream *s);
int  venc_request_idr(void);
int  venc_set_bitrate(unsigned kbps);
void venc_stop(void);
void venc_down(void);

#endif /* VENC_CORE_H */
