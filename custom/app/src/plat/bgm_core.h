/* bgm_core.h — frame comparison on /dev/bgm without vendor libraries. Protocol and layouts are in the header of bgm_core.c. */
#ifndef PLAT_BGM_CORE_H
#define PLAT_BGM_CORE_H

#include <stdint.h>

struct bgm_map {
	uint32_t w, h, stride;		/* pixels; bytes per line */
	const uint8_t *bits;		/* a bit per pixel, the lowest is the leftmost; 1 — differs from the reference. Until the next call */
};

/* fd — an open /dev/bgm (media_consumers.c), w and h — luma frame size, w a multiple of 8. */
int bgm_up(int fd, uint32_t w, uint32_t h);
void bgm_down(void);			/* the video memory stays with the process until the next bgm_up */

/* paddr is the physical address of a w*h frame. Both return when the hardware is done (1–3 ms). */
int bgm_set_ref(uint32_t paddr);			/* make the frame the reference one (the driver keeps its own copy) */
int bgm_diff(uint32_t paddr, struct bgm_map *m);	/* compare a frame with the reference */

#endif
