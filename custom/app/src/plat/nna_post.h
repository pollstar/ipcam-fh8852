/* nna_post.h — parsing the output of the persondet.nbg network into boxes. No hardware: builds on a PC too. */
#ifndef PLAT_NNA_POST_H
#define PLAT_NNA_POST_H

#include <stdint.h>

struct nna_box { float score, x0, y0, x1, y1; };	/* fractions of the frame, may go outside 0..1 */

/* Section 4 of the model file. base is nna_net.post_ofs, size is nna_net.post_size: they are used to check at once that
 * all outputs lie inside the result buffer. 0 — parsed, -1 — unfamiliar network. */
int nna_post_init(const uint8_t *par, uint32_t len, uint32_t base, uint32_t size);

/* Boxes in descending score order after duplicate suppression, at most max. From one thread. */
int nna_post_decode(const uint8_t *out, float thr, struct nna_box *box, int max);

#endif
