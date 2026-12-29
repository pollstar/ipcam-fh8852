/*
 * bgm_core.c — frame comparison on the Fullhan hardware block: the /dev/bgm protocol taken from bgm.ko.
 *
 * WHAT THE CHIP CAN DO. FH8852V201 has no Gaussian mixtures that the FH_BGM_ADV_* names speak of: the block version register
 * answers 2, and with that bgm_get_func_def_by_workmode disables them in any mode (verified: the "not background" maps come with
 * a zero address). One map remains: a pixel differs from the REFERENCE frame by more than 15 luma units. The threshold
 * is fixed. Single pixels are filtered out, blobs are dilated by a pixel.
 *
 * The reference is not the previous frame. The driver keeps a copy and changes it itself once every hundreds of frames (bgm_update_bg_frm): after
 * turning the camera the map stayed filled although the picture was still. The REINIT command makes the next
 * submitted frame the reference, so the comparison interval is chosen by whoever calls bgm_set_ref.
 *
 * The library (FH_BGM_* in libdsp) does not fit this module: it is of another version. Its SetCapality is 12 bytes, the driver
 * accepts 8; GetHWStatus — 232 against 160. So the numbers and layouts are taken from bgm.ko itself (bgm_ioctrl).
 *
 * The memory is one block of video memory (177120 bytes for 240x136), the driver carves it up (bgm_chn_mem_init).
 *
 * The channel must be torn down by ourselves (DESTROY): on device close the driver calls its teardown function without
 * a parameter, and the channel may be left with a reference to already returned video memory. That is also why bgm_up starts with a teardown.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "bgm_core.h"

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align, const char *name);

#define BGM_SET_MODE	0xc0084200u	/* {channel, mode}, only while there is no channel */
#define BGM_QUERY_MEM	0xc0104202u	/* {channel, w, h, -> bytes} */
#define BGM_CREATE	0xc0184203u	/* {channel, w, h, phys, virt, bytes} */
#define BGM_DESTROY	0xc0044204u
#define BGM_SET_ATTR	0xc0144205u	/* {channel, w, h, unused, Gaussian reset period — there are none here} */
#define BGM_START	0xc0044207u
#define BGM_STOP	0xc0044208u
#define BGM_SUBMIT	0xc0204209u	/* {channel, w, h, phys, pts, pts, 0, 0} */
#define BGM_HW_STAT	0xc0a0420au	/* {channel, wait ms (0 — last ready one)} -> 160 bytes, see bgm_wait */
#define BGM_REINIT	0xc004420eu

#define MODE_DIFF	2u		/* one set of buffers and only the difference */
#define BGM_NOT_READY	0x800e4087u
#define WAIT_STEP_MS	2
#define WAIT_MAX_MS	200

static struct {
	int fd, chn, on;
	uint32_t w, h;
	uint32_t mem[3];		/* {physical, in process, size} */
	uint32_t seq;			/* frame tag instead of pts */
} b = { .fd = -1 };

/* Driver codes (0x800exxxx) come straight from ioctl and do not fit into errno. */
static int cmd(unsigned long nr, void *arg, const char *what)
{
	int r;

	errno = 0;
	r = ioctl(b.fd, nr, arg);
	if (r == 0)
		return 0;
	fprintf(stderr, "BGM %s: returned 0x%08x, errno %d\n", what, (unsigned)r, errno);
	return -1;
}

int bgm_up(int fd, uint32_t w, uint32_t h)
{
	uint32_t q[4] = { 0, w, h, 0 }, m[2] = { 0, MODE_DIFF }, c[6] = { 0, w, h }, a[5] = { 0, w, h };
	uint32_t chn = 0;

	if (fd < 0 || w % 8)
		return -1;
	b.fd = fd;
	if (cmd(BGM_DESTROY, &chn, "destroy") || cmd(BGM_SET_MODE, m, "set_mode") || cmd(BGM_QUERY_MEM, q, "query_mem"))
		return -1;
	/* There is nothing to free libvmm blocks with, so one taken once also serves the next start. */
	if (!b.mem[1] || b.mem[2] < q[3]) {
		if (buffer_malloc_withname(b.mem, q[3], 0x400, "bgm") || !b.mem[1]) {
			fprintf(stderr, "BGM: not enough video memory, need %u B\n", (unsigned)q[3]);
			memset(b.mem, 0, sizeof b.mem);
			return -1;
		}
		b.mem[2] = q[3];
	}
	c[3] = b.mem[0];
	c[4] = b.mem[1];
	c[5] = b.mem[2];
	if (cmd(BGM_CREATE, c, "create"))
		return -1;
	b.chn = 1;
	b.w = w;
	b.h = h;
	if (cmd(BGM_SET_ATTR, a, "set_attr") || cmd(BGM_START, &chn, "start")) {
		bgm_down();
		return -1;
	}
	b.on = 1;
	return 0;
}

void bgm_down(void)
{
	uint32_t chn = 0;

	if (b.on)
		cmd(BGM_STOP, &chn, "stop");
	b.on = 0;
	if (b.chn)
		cmd(BGM_DESTROY, &chn, "destroy");
	b.chn = 0;
}

/*
 * The reply, in words: [2] w, [3] h; then buffers of four words each {phys, virt, size, kernel address}: [4] and [8] "not background"
 * (empty on this chip), [12] number of runs in lines, [16] runs, [20] and [24] difference; [34..35] pts.
 *
 * Waiting by the driver's means is impossible: a command with a non-zero timeout first clears the readiness flag, while the hardware
 * finishes in a millisecond, and the ready result was lost (failure 0x800e400a, every tenth frame). So we take
 * the last ready one without waiting and recognise ours by the tag.
 */
static int run(uint32_t paddr, uint32_t a[40])
{
	uint32_t s[8] = { 0, b.w, b.h, paddr, ++b.seq };
	int rc, t;

	if (!b.on || cmd(BGM_SUBMIT, s, "submit"))
		return -1;
	for (t = 0; t < WAIT_MAX_MS; t += WAIT_STEP_MS) {
		usleep(WAIT_STEP_MS * 1000);
		memset(a, 0, 40 * sizeof *a);
		rc = ioctl(b.fd, BGM_HW_STAT, a);
		if (rc == 0 && a[34] == b.seq)
			return 0;
		if (rc && (uint32_t)rc != BGM_NOT_READY) {
			fprintf(stderr, "BGM hw_stat: returned 0x%08x, errno %d\n", (unsigned)rc, errno);
			return -1;
		}
	}
	fprintf(stderr, "BGM: no result in %d ms\n", WAIT_MAX_MS);
	return -1;
}

int bgm_set_ref(uint32_t paddr)
{
	uint32_t a[40], chn = 0;

	return cmd(BGM_REINIT, &chn, "reinit") ? -1 : run(paddr, a);
}

int bgm_diff(uint32_t paddr, struct bgm_map *m)
{
	uint32_t a[40], ofs;

	if (run(paddr, a))
		return -1;
	m->w = b.w;
	m->h = b.h;
	m->stride = b.w / 8;
	ofs = a[24] - b.mem[0];
	if (a[24] < b.mem[0] || ofs > b.mem[2] || m->stride * m->h > b.mem[2] - ofs) {
		fprintf(stderr, "BGM: map at address 0x%x is outside its block\n", (unsigned)a[24]);
		return -1;
	}
	m->bits = (const uint8_t *)(uintptr_t)(b.mem[1] + ofs);
	return 0;
}
