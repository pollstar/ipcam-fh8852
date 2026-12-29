/*
 * npuprobe.c — hal_npu.c on a live frame: the video pipeline is brought up as in vrec, but without recording and network.
 * Stop vrec for this time (run.sh stop), then start it. Do not hold longer than 300 s: wdog will reboot the camera.
 *
 *   custom/tools/build.sh npuprobe
 *   npuprobe MODEL SECONDS [FRAME.raw]
 *
 * Writes the boxes of each pass and the encoder rate: the network must not disturb it. FRAME.raw is the last channel 2 frame
 * (512x288 RGBA), see nna_post.py view. At the end the network is torn down and brought up once more.
 */
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "core/core.h"
#include "hal/hal_npu.h"
#include "hal/hal_video.h"
#include "vpss_core.h"

volatile sig_atomic_t g_stop;		/* in vrec it comes from vrec.c */
static volatile unsigned frames;

static void on_sig(int n) { (void)n; g_stop = 1; }

static void *drain(void *arg)
{
	struct pipe *p = arg;
	struct hal_frame f;

	while (!p->stop)
		if (hal_venc_get(p, &f, 200) == 1) {
			frames++;
			hal_venc_release(p, &f);
		}
	return NULL;
}

/* The driver gives the address, this is ordinary video memory: reading it through /dev/mem is safe. */
static void dump(const char *path)
{
	struct vpss_frame f;
	size_t len = 512 * 288 * 4;
	int fd, i;
	FILE *o;
	void *m;

	for (i = 0; vpss_get_frame(2, 300, &f) < 0; i++)
		if (i == 5)
			return;
	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	m = fd < 0 ? MAP_FAILED : mmap(NULL, len, PROT_READ, MAP_SHARED, fd, f.paddr);
	if (m != MAP_FAILED && (o = fopen(path, "wb"))) {
		printf("frame %ux%u, planes %u, mode %u: %s\n", (unsigned)f.width, (unsigned)f.height,
		       (unsigned)f.planes, (unsigned)f.format, fwrite(m, 1, len, o) == len ? path : "NOT WRITTEN");
		fclose(o);
	}
	if (m != MAP_FAILED)
		munmap(m, len);
	if (fd >= 0)
		close(fd);
	vpss_release_frame(2, f.index);
}

static int look(struct pipe *p, double sec, float thr)
{
	double t0 = now_sec(), inf = 0, post = 0, imax = 0;
	unsigned f0 = frames;
	int runs = 0, none = 0, bad = 0;

	while (!g_stop && now_sec() - t0 < sec && bad < 5) {
		struct hal_npu_result r;
		int rc = hal_npu_run(p, thr, NULL, &r);

		if (rc == 1)
			hal_npu_release(p);
		none += rc == 0;
		bad += rc < 0;
		if (rc != 1)
			continue;
		runs++;
		inf += r.infer_ms;
		post += r.post_ms;
		if (r.infer_ms > imax)
			imax = r.infer_ms;
		if (r.n) {
			printf("%6.2f s:", now_sec() - t0);
			for (int i = 0; i < r.n; i++)
				printf("  %.2f [%.2f %.2f %.2f %.2f]", r.box[i].score, r.box[i].x0, r.box[i].y0,
				       r.box[i].x1, r.box[i].y1);
			puts("");
		}
	}
	sec = now_sec() - t0;
	printf("runs %d (%.1f/s), without a frame %d, failures %d; network %.1f ms (max %.1f), parsing %.1f ms; encoder %.1f fps\n",
	       runs, runs / sec, none, bad, runs ? inf / runs : 0, imax, runs ? post / runs : 0, (frames - f0) / sec);
	return runs && !bad ? 0 : -1;
}

int main(int argc, char **argv)
{
	struct pipe *p = &pipes[0];
	pthread_t th;
	int rc = 1, venc = 0, run = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc < 3)
		return fprintf(stderr, "npuprobe MODEL SECONDS [FRAME.raw]\n"), 2;
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	cfg.gop_sec = 2;
	p->width = 1920;
	p->height = 1080;
	p->fps = 25;
	p->kbps = 2048;
	p->rot180 = 1;				/* as in vrec.conf: the camera hangs upside down */
	if (hal_video_init())
		return 1;
	if (hal_vi_start(p))
		goto out;
	venc = hal_venc_create(p) == 0;
	if (!venc || hal_venc_start(p))
		goto stop;
	run = pthread_create(&th, NULL, drain, p) == 0;
	sleep(4);				/* exposure and white balance */
	{
		unsigned f0 = frames;

		sleep(2);
		printf("before the network: encoder %.1f fps\n", (frames - f0) / 2.0);
	}
	if (hal_npu_init(argv[1]) || hal_npu_open(p))
		goto stop;
	rc = look(p, atof(argv[2]), 0.3f);
	if (argc > 3)
		dump(argv[3]);
	hal_npu_deinit();
	puts("-- starting the network again");
	rc |= hal_npu_init(argv[1]) || hal_npu_open(p) || look(p, 3, 0.3f);
	hal_npu_deinit();
stop:
	p->stop = 1;
	if (run)
		pthread_join(th, NULL);
	if (venc) {
		hal_venc_stop(p);
		hal_venc_destroy(p);
	}
	hal_vi_stop(p);
out:
	hal_video_deinit();
	printf("done: %s\n", rc ? "ERROR" : "no errors");
	return rc != 0;
}
