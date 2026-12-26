/* Снимки JPEG на /dev/jpeg — см. jpeg_core.c */
#ifndef JPEG_CORE_H
#define JPEG_CORE_H

#include <stdint.h>

struct jpeg_frame {
	const uint8_t *data;		/* в буфере кодера, до jpeg_release */
	unsigned len;
};

/* Канал и буфер под кадры до w x h. jpgfd — открытый /dev/jpeg. */
int  jpeg_up(int jpgfd, unsigned w, unsigned h);
/* Один снимок с канала VPSS. mpfd — открытый /dev/media_process, quality 1..100, больше — лучше.
 * 0 — снимок в out, вернуть его jpeg_release; 1 — не поместился в буфер, взять качество ниже; -1 — не вышло.
 * После 1 и -1 возвращать нечего. */
int  jpeg_shot(int mpfd, unsigned vpss_chn, unsigned quality, struct jpeg_frame *out);
void jpeg_release(void);
/* Звать до закрытия каналов VPSS и /dev/jpeg. Без jpeg_up безвредно. */
void jpeg_down(void);

#endif /* JPEG_CORE_H */
