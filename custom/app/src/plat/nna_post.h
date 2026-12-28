/* nna_post.h — разбор выхода сети persondet.nbg в рамки. Без железа: собирается и на ПК. */
#ifndef PLAT_NNA_POST_H
#define PLAT_NNA_POST_H

#include <stdint.h>

struct nna_box { float score, x0, y0, x1, y1; };	/* доли кадра, могут выходить за 0..1 */

/* Секция 4 файла модели. base — nna_net.post_ofs, size — nna_net.post_size: по ним сразу проверяется, что
 * все выходы лежат внутри буфера результата. 0 — разобрана, -1 — сеть незнакомая. */
int nna_post_init(const uint8_t *par, uint32_t len, uint32_t base, uint32_t size);

/* Рамки по убыванию score после подавления дублей, не больше max. Из одного потока. */
int nna_post_decode(const uint8_t *out, float thr, struct nna_box *box, int max);

#endif
