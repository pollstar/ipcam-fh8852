/* nna_core.h — running a network on the Fullhan accelerator (/dev/nna) without vendor libraries. */
#ifndef PLAT_NNA_CORE_H
#define PLAT_NNA_CORE_H

#include <stddef.h>
#include <stdint.h>

struct nna_net {                /* from the model file, filled by nna_load */
	uint32_t w, h, ch;      /* input: pixels and bytes per pixel */
	uint32_t type;          /* 1 — persondet */
	uint32_t post_size;     /* bytes in the result of one run */
	uint32_t post_ofs;      /* output offsets in the model are counted from it */
	uint32_t main_size;     /* video memory: weights, commands, feature maps */
	uint32_t post_total;    /* video memory: result queue */
	const uint8_t *par;     /* section 4: output parsing parameters, until nna_down */
	uint32_t par_len;
};

int  nna_open(void);                    /* /dev/nna; 0 — opened */
int  nna_post_bufs(void);               /* driver setting (stock takes it), -1 — error */
int  nna_load(const char *model, struct nna_net *net);  /* parse the file; does not touch video memory */
int  nna_up(void);                      /* allocate memory, upload weights, create the graph */

/* Frame: phys is the physical address of w*h*ch bytes. */
int  nna_submit(uint32_t phys, uint64_t pts);
/* Waits for the result (the driver up to 500 ticks, then resets the block itself). *out lives until nna_release. */
int  nna_get(const uint8_t **out);
int  nna_release(void);
void nna_down(void);                    /* video memory stays with the process until the next nna_up */

#endif
