/* JPEG snapshots on /dev/jpeg — see jpeg_core.c */
#ifndef JPEG_CORE_H
#define JPEG_CORE_H

#include <stdint.h>

struct jpeg_frame {
	const uint8_t *data;		/* in the encoder buffer, until jpeg_release */
	unsigned len;
};

/* Channel and buffer for frames up to w x h. jpgfd is an open /dev/jpeg. */
int  jpeg_up(int jpgfd, unsigned w, unsigned h);
/* One snapshot from a VPSS channel. mpfd is an open /dev/media_process, quality 1..100, higher is better.
 * 0 — the snapshot is in out, return it with jpeg_release; 1 — did not fit into the buffer, take a lower quality; -1 — failed.
 * After 1 and -1 there is nothing to return. */
int  jpeg_shot(int mpfd, unsigned vpss_chn, unsigned quality, struct jpeg_frame *out);
void jpeg_release(void);
/* Call before closing the VPSS channels and /dev/jpeg. Harmless without jpeg_up. */
void jpeg_down(void);

#endif /* JPEG_CORE_H */
