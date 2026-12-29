/*
 * nna_post.c — parsing the output of persondet.nbg. The model is POST_PROCESSOR_Process of the stock ipcam
 * (doc/disasm/c/nna_stock.c), cross-checked with custom/tools/nna_post.py.
 *
 * The network is an SSD: the frame is covered with grids, each cell holds square anchors of several sizes, and the small ones are also
 * multiplied (density d: d x d centres per cell). For an anchor the network gives a class (logit) and a box (centre shift and
 * logarithm of the size) with variances 0.1 and 0.2. Everything is uint8 with a common scale and zero point per output.
 *
 * The numbers are taken from section 4 of the model itself, all fields in a row without alignment:
 *   u32 version (1003), u16 outputs, outputs of 40 b each, i32 {w, h, method, type, classes}, 12 b, f32 NMS,
 *   u16 grids, a grid: u16 {w, h, k}, u16 size[k], density[k], ratios[k], f32 ratios.
 * An output: i32 {offset, width, height, channels, ?, ?, point stride, line stride, zero}, f32 scale.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nna_post.h"

#define MAX_GRID 8
#define MAX_SIZE 4
#define MAX_CAND 128		/* boxes before duplicate suppression: there are about ten per person */

struct outp { uint32_t ofs, px, row; int zero; float scale; };

static struct {
	int ngrid;
	float nms;
	struct grid {
		int w, h, n;
		struct outp cls, box;
		struct { int dens; float w, h; } a[MAX_SIZE];	/* anchor in fractions of the frame */
	} g[MAX_GRID];
} m;

struct rd { const uint8_t *p, *end; int bad; };

static void rd(struct rd *r, void *d, uint32_t n)
{
	if (r->bad || (uint32_t)(r->end - r->p) < n) {
		r->bad = 1;
		memset(d, 0, n);
		return;
	}
	memcpy(d, r->p, n);
	r->p += n;
}

static int rd16(struct rd *r) { uint16_t v; rd(r, &v, 2); return v; }

/* The output lies entirely inside the buffer: a w x h grid, n bytes per cell. */
static int out_fits(const struct outp *o, int w, int h, int n, uint32_t size)
{
	uint64_t last = (uint64_t)o->ofs + (uint64_t)(h - 1) * o->row + (uint64_t)(w - 1) * o->px + n;

	return n <= (int)o->px && o->row < size && o->px < size && last <= size;
}

int nna_post_init(const uint8_t *par, uint32_t len, uint32_t base, uint32_t size)
{
	struct rd r = { par, par + len, 0 };
	struct outp o[2 * MAX_GRID];
	uint32_t ver;
	int32_t hd[8];
	int nout, i, k;

	m.ngrid = 0;
	rd(&r, &ver, 4);
	nout = rd16(&r);
	if (ver != 1003 || nout < 2 || nout > 2 * MAX_GRID || nout % 2)
		goto unknown;
	for (i = 0; i < nout; i++) {
		int32_t v[9];

		rd(&r, v, sizeof v);
		rd(&r, &o[i].scale, 4);
		if ((uint32_t)v[0] < base || v[6] <= 0 || v[7] <= 0)
			goto unknown;
		o[i].ofs = (uint32_t)v[0] - base;
		o[i].px = v[6];
		o[i].row = v[7];
		o[i].zero = v[8];
	}
	rd(&r, hd, sizeof hd);
	rd(&r, &m.nms, 4);
	/* method 1 is SSD, type 3 is people; several classes change both the output layout and the selection */
	if (r.bad || hd[0] <= 0 || hd[1] <= 0 || hd[2] != 1 || hd[3] != 3 || hd[4] != 1)
		goto unknown;
	if (rd16(&r) != nout / 2)
		goto unknown;
	for (i = 0; i < nout / 2; i++) {
		struct grid *g = &m.g[i];
		int sz[MAX_SIZE], n = 0;

		g->w = rd16(&r);
		g->h = rd16(&r);
		g->n = rd16(&r);
		if (r.bad || !g->w || !g->h || g->n < 1 || g->n > MAX_SIZE)
			goto unknown;
		for (k = 0; k < g->n; k++)
			sz[k] = rd16(&r);
		for (k = 0; k < g->n; k++) {
			g->a[k].dens = rd16(&r);
			n += g->a[k].dens * g->a[k].dens;
		}
		for (k = 0; k < g->n; k++)
			if (rd16(&r) != 1)
				goto unknown;
		for (k = 0; k < g->n; k++) {
			float ratio;

			rd(&r, &ratio, 4);
			if (r.bad || !(ratio > 0))
				goto unknown;
			g->a[k].w = sz[k] * sqrtf(ratio) / hd[0];
			g->a[k].h = sz[k] / sqrtf(ratio) / hd[1];
		}
		g->cls = o[2 * i];
		g->box = o[2 * i + 1];
		if (!out_fits(&g->cls, g->w, g->h, n, size) || !out_fits(&g->box, g->w, g->h, 4 * n, size))
			goto unknown;
	}
	m.ngrid = nout / 2;
	return 0;
unknown:
	fprintf(stderr, "NNA: параметры разбора незнакомые (версия %u, выходов %d)\n", (unsigned)ver, nout);
	return -1;
}

static float iou(const struct nna_box *a, const struct nna_box *b)
{
	float w = fminf(a->x1, b->x1) - fmaxf(a->x0, b->x0);
	float h = fminf(a->y1, b->y1) - fmaxf(a->y0, b->y0);
	float in = w > 0 && h > 0 ? w * h : 0;

	return in / ((a->x1 - a->x0) * (a->y1 - a->y0) + (b->x1 - b->x0) * (b->y1 - b->y0) - in);
}

int nna_post_decode(const uint8_t *out, float thr, struct nna_box *box, int max)
{
	static struct nna_box c[MAX_CAND];
	int n = 0, kept = 0, i, j, k, x, y, dx, dy;

	if (thr < 0.01f)
		thr = 0.01f;
	if (thr > 0.99f)
		thr = 0.99f;
	for (i = 0; i < m.ngrid; i++) {
		const struct grid *g = &m.g[i];
		/* The threshold is expressed directly in output bytes: exponents are needed only for the few that pass. */
		float lim = g->cls.zero + logf(thr / (1 - thr)) / g->cls.scale;

		for (y = 0; y < g->h; y++)
		for (x = 0; x < g->w; x++) {
			const uint8_t *pc = out + g->cls.ofs + y * g->cls.row + x * g->cls.px;
			const uint8_t *pb = out + g->box.ofs + y * g->box.row + x * g->box.px;

			for (k = 0; k < g->n; k++)
			for (dy = 0; dy < g->a[k].dens; dy++)
			for (dx = 0; dx < g->a[k].dens; dx++, pc++, pb += 4) {
				struct nna_box b;
				float t[4], cx, cy, w, h;
				int q = *pc;

				if (q < lim)
					continue;
				for (j = 0; j < 4; j++)
					t[j] = (pb[j] - g->box.zero) * g->box.scale;
				cx = (x + (dx + 0.5f) / g->a[k].dens) / g->w + t[0] * 0.1f * g->a[k].w;
				cy = (y + (dy + 0.5f) / g->a[k].dens) / g->h + t[1] * 0.1f * g->a[k].h;
				w = g->a[k].w * expf(0.2f * t[2]) / 2;
				h = g->a[k].h * expf(0.2f * t[3]) / 2;
				b = (struct nna_box){ 1 / (1 + expf((g->cls.zero - q) * g->cls.scale)),
						      cx - w, cy - h, cx + w, cy + h };
				/* insertion in descending order; overflow loses the weakest */
				if (n == MAX_CAND && c[n - 1].score >= b.score)
					continue;
				for (j = n < MAX_CAND ? n++ : n - 1; j > 0 && c[j - 1].score < b.score; j--)
					c[j] = c[j - 1];
				c[j] = b;
			}
		}
	}
	for (i = 0; i < n && kept < max; i++) {
		for (j = 0; j < kept && iou(&c[i], &box[j]) <= m.nms; j++)
			;
		if (j == kept)
			box[kept++] = c[i];
	}
	return kept;
}
