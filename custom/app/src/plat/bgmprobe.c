/*
 * bgmprobe.c — step-by-step frame comparison on bgm.ko next to a running vrec: vrec brings up the video pipeline, the probe only
 * reads the downscaled luma frame. It needs 173 KB of free video memory (cat /proc/driver/vmm).
 * There is only one bgm channel: vrec with motion (FEAT_MOTION=1) and the probe can't coexist — bgm_up would tear down vrec's.
 *
 *   custom/tools/build.sh bgmprobe
 *   bgmprobe luma FRAME.raw            a luma frame from the VPU, bgm is not touched
 *   bgmprobe run SECONDS STEP [FILE]    compare with the frame STEP frames back. FILE gets every comparison:
 *                                      luma w*h, map w/8*h; first comes the reference frame with an empty map
 */
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "bgm_core.h"
#include "vpss_core.h"

static volatile sig_atomic_t stop;
static void on_sig(int n) { (void)n; stop = 1; }

static double ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* The driver gives the address, this is ordinary video memory: reading it via /dev/mem is safe. */
static int put_luma(int mem, const struct vpss_luma *l, FILE *o)
{
	uint32_t ofs = l->paddr & 4095, len = l->stride * l->h + ofs;
	uint8_t *m = mmap(NULL, len, PROT_READ, MAP_SHARED, mem, l->paddr - ofs);

	if (m == MAP_FAILED)
		return -1;
	for (uint32_t y = 0; y < l->h; y++)
		fwrite(m + ofs + y * l->stride, 1, l->w, o);
	munmap(m, len);
	return 0;
}

int main(int argc, char **argv)
{
	static uint8_t map[64 * 1024];
	struct vpss_luma l;
	struct bgm_map r;
	FILE *o = NULL;
	int fd = -1, mem, n = 0, bad = 0, step, i, rc = 1;
	double t0, t, hw = 0, hwmax = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc < 3)
		return fprintf(stderr, "bgmprobe luma FILE | run SECONDS STEP [FILE]\n"), 2;
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	mem = open("/dev/mem", O_RDONLY | O_SYNC);
	if (mem < 0 || vpss_open() || vpss_get_bgm(&l))
		return 1;
	fprintf(stderr, "luma: %ux%u, stride %u, 0x%x, pts %llu\n", (unsigned)l.w, (unsigned)l.h,
		(unsigned)l.stride, (unsigned)l.paddr, (unsigned long long)l.pts);
	if (!strcmp(argv[1], "luma")) {
		if ((o = fopen(argv[2], "wb")))
			rc = put_luma(mem, &l, o) || fclose(o);
		vpss_close();
		return rc;
	}
	if (argc < 4 || l.stride != l.w || l.w / 8 * l.h > sizeof map)
		goto out;
	step = atoi(argv[3]);
	fd = open("/dev/bgm", O_RDWR);
	if (bgm_up(fd, l.w, l.h) || bgm_set_ref(l.paddr))
		goto out;
	if (argc > 4 && (o = fopen(argv[4], "wb"))) {
		put_luma(mem, &l, o);
		fwrite(map, 1, l.w / 8 * l.h, o);
	}
	t0 = ms();
	while (!stop && ms() - t0 < atof(argv[2]) * 1e3 && bad < 5) {
		for (i = 0; i < step && !vpss_get_bgm(&l); i++)
			;
		t = ms();
		if (i < step || bgm_diff(l.paddr, &r)) {
			bad++;
			continue;
		}
		memcpy(map, r.bits, r.stride * r.h);
		bad += bgm_set_ref(l.paddr) < 0;
		t = ms() - t;
		hw += t;
		if (t > hwmax)
			hwmax = t;
		n++;
		if (o) {
			put_luma(mem, &l, o);
			fwrite(map, 1, r.stride * r.h, o);
		}
	}
	if (n)
		fprintf(stderr, "comparisons %d (%.1f/s), failures %d; each, including the reference update, %.2f ms (max %.2f)\n",
			n, n * 1e3 / (ms() - t0), bad, hw / n, hwmax);
	rc = !n || bad;
	if (o)
		fclose(o);
out:
	bgm_down();
	if (fd >= 0)
		close(fd);
	vpss_close();
	return rc;
}
