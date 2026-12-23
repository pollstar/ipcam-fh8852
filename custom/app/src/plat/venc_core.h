/* Кодер H.264 на /dev/enc — см. venc_core.c */
#ifndef VENC_CORE_H
#define VENC_CORE_H

#include <stdint.h>

int  venc_up(unsigned chn, uint32_t w, uint32_t h);
void venc_down(void);
int  venc_fd(void);

#endif /* VENC_CORE_H */
