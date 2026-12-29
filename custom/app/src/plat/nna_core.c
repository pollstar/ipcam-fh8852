/*
 * nna_core.c — a network on the Fullhan accelerator: the /dev/nna protocol taken from stock.
 *
 * Sources: FH_NNA_* in the stock ipcam (doc/disasm/c/nna_stock.c) and nna.ko (nna_ioctl,
 * nna_graph_init, nna_submit_graph, nna_get_graph_info).
 *
 * The .nbg file is records {u32 type, u32 length, data}: 7 version, 3 weights, 2 biases, 5 info,
 * 4 output parsing parameters, 6 commands (0x60 bytes each), the last one.
 *
 * Memory is two blocks of video memory. The first is cut up by the driver itself (media_malloc), which returns where
 * to put the weights and biases; the second is the result queue, one buffer fewer than declared.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "nna_core.h"

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

#define NNA_INIT_NET     0xc0705700u	/* 112 b, nna_graph_init     */
#define NNA_SUBMIT       0xc0205701u	/*  32 b, nna_submit_graph   */
#define NNA_GET_INFO     0xc0685702u	/* 104 b, nna_get_graph_info */
#define NNA_RELEASE      0xc0705703u	/* 112 b, nna_release_graph  */
#define NNA_DEINIT       0xc0085704u	/*   8 b, nna_destory_graph  */
#define NNA_POSTBUF_NUM  0xc0045705u	/*   4 b                     */

#define CHN   0
#define CMD   0x60
#define AL(x) (((x) + 0x7fu) & ~0x7fu)

enum { SEC_BIAS = 2, SEC_KERNEL, SEC_POST, SEC_INFO, SEC_CMD, SEC_VER, SEC_N };

static struct {
	int fd, up;
	FILE *f;
	struct { uint32_t ofs, len; } sec[SEC_N];
	uint8_t *cmd, *par;
	uint32_t ncmd, cnt[4], fm, layers, bufs;
	uint32_t main[3], post[3];	/* {physical, in-process, size} */
	struct nna_net net;
} n = { .fd = -1 };

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint32_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

/* Driver codes (0x8104xxxx) come straight from ioctl and don't fit into errno. */
static int cmd(unsigned long nr, void *arg, const char *what)
{
	int r;

	errno = 0;
	r = ioctl(n.fd, nr, arg);
	if (r == 0)
		return 0;
	fprintf(stderr, "NNA %s: returned 0x%08x, errno %d\n", what, (unsigned)r, errno);
	return -1;
}

int nna_open(void)
{
	n.fd = open("/dev/nna", O_RDWR | O_CLOEXEC);
	if (n.fd < 0)
		fprintf(stderr, "NNA: /dev/nna: %s\n", strerror(errno));
	return n.fd < 0 ? -1 : 0;
}

int nna_post_bufs(void)
{
	uint32_t v = 0;

	return cmd(NNA_POSTBUF_NUM, &v, "postbuf_num") ? -1 : (int)v;
}

/* fh_nna_clc_mac_size: how many bytes of feature map a command writes. */
static uint32_t mac_size(const uint8_t *c)
{
	uint32_t rows = rd16(c + 0x14) + 1;

	if (c[0x1f])
		rows /= c[0x1f] + 1u;
	return (rd32(c + 0x28) + 1) * 4 * rows;
}

/* fh_nna_nbg_calc_fmsize and fh_nna_cla_cmd_num. */
static void scan_cmds(void)
{
	uint32_t top = rd32(n.cmd + 0x150) + mac_size(n.cmd + 0x120);

	memset(n.cnt, 0, sizeof n.cnt);
	for (uint32_t i = 0; i < n.ncmd; i++) {
		const uint8_t *c = n.cmd + i * CMD;
		uint8_t kind = c[0x58], op = c[0x59];

		if (kind == 0) {
			uint32_t end = rd32(c + 0x30) + mac_size(c);

			if (end > top)
				top = end;
			n.cnt[3]++;
		}
		if (op < 4 && kind == 1)
			n.cnt[2]++;
		if (op == 4 || op == 5)
			n.cnt[1]++;
		if (op == 6 || op == 7)
			n.cnt[0]++;
	}
	n.fm = AL(top);
}

static int rd_at(uint32_t ofs, void *p, uint32_t len)
{
	return fseek(n.f, ofs, SEEK_SET) || fread(p, 1, len, n.f) != len ? -1 : 0;
}

int nna_load(const char *model, struct nna_net *net)
{
	uint8_t info[48];
	uint32_t h[2] = { 0, 0 }, ofs = 0, size;

	/* The result ring has bufs - 1 entries, the driver takes the number from INIT_NET. One is enough for us:
	 * frame, result, release go strictly in turn. Stock keeps two (nna_post_bufs = 3). */
	n.bufs = 2;
	if (!(n.f = fopen(model, "rb"))) {
		fprintf(stderr, "NNA: %s: %s\n", model, strerror(errno));
		return -1;
	}
	fseek(n.f, 0, SEEK_END);
	size = ftell(n.f);
	while (h[0] != SEC_CMD) {
		if (size - ofs < 8 || rd_at(ofs, h, 8) || h[0] < 1 || h[0] >= SEC_N || h[1] > size - ofs - 8)
			goto bad;
		n.sec[h[0]].ofs = ofs + 8;
		n.sec[h[0]].len = h[1];
		ofs += 8 + h[1];
	}
	n.ncmd = n.sec[SEC_CMD].len / CMD;
	if (n.sec[SEC_INFO].len != sizeof info || rd_at(n.sec[SEC_INFO].ofs, info, sizeof info) ||
	    !n.sec[SEC_KERNEL].len || !n.sec[SEC_BIAS].len || n.ncmd < 4 || n.ncmd > 0x1000)
		goto bad;
	if (!(n.cmd = malloc(n.ncmd * CMD)) || rd_at(n.sec[SEC_CMD].ofs, n.cmd, n.ncmd * CMD))
		goto bad;
	if (!(n.par = malloc(n.sec[SEC_POST].len + 1)) || rd_at(n.sec[SEC_POST].ofs, n.par, n.sec[SEC_POST].len))
		goto bad;
	n.net.par = n.par;
	n.net.par_len = n.sec[SEC_POST].len;
	scan_cmds();
	n.layers = rd32(info + 4);
	n.net.type = rd32(info);
	n.net.w = rd32(info + 8);
	n.net.h = rd32(info + 12);
	n.net.ch = rd32(info + 16);
	n.net.post_ofs = rd32(info + 40);
	n.net.post_size = rd32(info + 44);
	n.net.main_size = (n.cnt[0] + n.cnt[1] + n.cnt[2]) * 0x28 + n.cnt[3] * 0x38 +
			  AL(n.sec[SEC_KERNEL].len) + AL(n.sec[SEC_BIAS].len) + n.fm;
	n.net.post_total = (n.bufs - 1) * AL(n.net.post_size);
	*net = n.net;
	return 0;
bad:
	fprintf(stderr, "NNA: %s: not a Fullhan model, or the file is truncated\n", model);
	return -1;
}

/* A file section goes into video memory at the address the driver assigned. */
static int put(int sec, uint32_t virt, uint32_t room)
{
	uint8_t buf[16384];
	uint32_t left = n.sec[sec].len;
	uint8_t *d = (uint8_t *)(uintptr_t)virt;

	if (virt < n.main[1] || left > room || virt - n.main[1] > n.net.main_size - left) {
		fprintf(stderr, "NNA: section %d: address 0x%x is outside the block\n", sec, (unsigned)virt);
		return -1;
	}
	if (fseek(n.f, n.sec[sec].ofs, SEEK_SET))
		return -1;
	while (left) {
		uint32_t k = left < sizeof buf ? left : sizeof buf;

		if (fread(buf, 1, k, n.f) != k)
			return -1;
		memcpy(d, buf, k);
		d += k;
		left -= k;
	}
	return 0;
}

/* There is nothing to free libvmm blocks with, so what was taken once serves the next run too. */
static int vmem(uint32_t b[3], uint32_t size, const char *name)
{
	if (b[1] && b[2] >= size)
		return 0;
	if (buffer_malloc_withname(b, size, 0x400, name)) {
		fprintf(stderr, "NNA: not enough video memory: %s, %u B\n", name, (unsigned)size);
		b[1] = b[2] = 0;
		return -1;
	}
	return 0;
}

int nna_up(void)
{
	uint32_t a[28] = { 0 };

	if (vmem(n.main, n.net.main_size, "nna-ch-0") || vmem(n.post, n.net.post_total, "nna-cache-ch-0"))
		return -1;
	a[0] = CHN;
	a[1] = n.sec[SEC_KERNEL].len;
	a[2] = n.sec[SEC_BIAS].len;
	a[3] = n.fm;
	a[4] = n.net.w * n.net.h * n.net.ch;
	a[5] = n.net.post_size;
	a[6] = n.bufs;
	a[7] = n.ncmd;
	a[9] = n.net.w;
	a[10] = n.net.h;
	a[11] = n.main[0];
	a[12] = n.main[1];
	a[13] = n.net.main_size;
	a[14] = n.post[0];
	a[15] = n.post[1];
	a[16] = n.net.post_total;
	a[27] = (uint32_t)(uintptr_t)n.cmd;
	if (cmd(NNA_INIT_NET, a, "init_net"))
		return -1;
	n.up = 1;
	/* Returned: [17..19] feature maps, [20..22] weights, [23..25] biases — {phys, in-process, size}. */
	if (put(SEC_KERNEL, a[21], a[22]) || put(SEC_BIAS, a[24], a[25]))
		return -1;
	free(n.cmd);
	n.cmd = NULL;
	fclose(n.f);
	n.f = NULL;
	return 0;
}

int nna_submit(uint32_t phys, uint64_t pts)
{
	uint32_t a[8] = { CHN, 0, 0, n.net.w, n.net.h, phys, (uint32_t)pts, (uint32_t)(pts >> 32) };

	return cmd(NNA_SUBMIT, a, "submit");
}

int nna_get(const uint8_t **out)
{
	uint32_t a[26] = { CHN, n.layers - 1 };

	if (cmd(NNA_GET_INFO, a, "get_info"))
		return -1;
	/* [15] — physical address of the result, inside the second block */
	if (a[15] < n.post[0] || a[15] - n.post[0] > n.net.post_total - n.net.post_size) {
		fprintf(stderr, "NNA: result at address 0x%x is outside its block\n", (unsigned)a[15]);
		return -1;
	}
	*out = (const uint8_t *)(uintptr_t)(n.post[1] + (a[15] - n.post[0]));
	return 0;
}

int nna_release(void)
{
	uint32_t a[28] = { CHN };

	return cmd(NNA_RELEASE, a, "release");
}

void nna_down(void)
{
	uint32_t a[2] = { CHN, 0 };

	if (n.up)
		cmd(NNA_DEINIT, a, "deinit");
	n.up = 0;
	if (n.fd >= 0)
		close(n.fd);
	n.fd = -1;
	free(n.cmd);
	free(n.par);
	n.cmd = n.par = NULL;
	memset(n.sec, 0, sizeof n.sec);
	if (n.f)
		fclose(n.f);
	n.f = NULL;
}
