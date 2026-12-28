/* bgm_core.h — сравнение кадров на /dev/bgm без вендорских библиотек. Протокол и раскладки — в шапке bgm_core.c. */
#ifndef PLAT_BGM_CORE_H
#define PLAT_BGM_CORE_H

#include <stdint.h>

struct bgm_map {
	uint32_t w, h, stride;		/* точек; байт в строке */
	const uint8_t *bits;		/* бит на точку, младший — левый; 1 — отличается от опорного. До следующего вызова */
};

/* fd — открытый /dev/bgm (media_consumers.c), w и h — размер кадра яркости, w кратна 8. */
int bgm_up(int fd, uint32_t w, uint32_t h);
void bgm_down(void);			/* видеопамять остаётся за процессом, до следующего bgm_up */

/* paddr — физический адрес кадра w*h. Обе возвращаются, когда железо закончило (1–3 мс). */
int bgm_set_ref(uint32_t paddr);			/* сделать кадр опорным (драйвер копирует его себе) */
int bgm_diff(uint32_t paddr, struct bgm_map *m);	/* сравнить кадр с опорным */

#endif
