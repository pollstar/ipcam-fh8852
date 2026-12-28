/*
 * npuprobe.c — hal_npu.c на живом кадре: видеотракт поднимается так же, как в vrec, но без записи и сети.
 * vrec на это время остановить (run.sh stop), потом запустить. Дольше 300 с не держать: wdog перезагрузит камеру.
 *
 *   custom/tools/build.sh npuprobe
 *   npuprobe МОДЕЛЬ СЕКУНД [КАДР.raw]
 *
 * Пишет рамки каждого прогона и частоту кодера: сеть не должна её сбивать. КАДР.raw — последний кадр канала 2
 * (512x288 RGBA), см. nna_post.py view. В конце сеть снимается и поднимается ещё раз.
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

volatile sig_atomic_t g_stop;		/* в vrec — из vrec.c */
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

/* Адрес даёт драйвер, это обычная видеопамять: читать её через /dev/mem безопасно. */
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
		printf("кадр %ux%u, плоскостей %u, режим %u: %s\n", (unsigned)f.width, (unsigned)f.height,
		       (unsigned)f.planes, (unsigned)f.format, fwrite(m, 1, len, o) == len ? path : "НЕ ЗАПИСАН");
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
			printf("%6.2f с:", now_sec() - t0);
			for (int i = 0; i < r.n; i++)
				printf("  %.2f [%.2f %.2f %.2f %.2f]", r.box[i].score, r.box[i].x0, r.box[i].y0,
				       r.box[i].x1, r.box[i].y1);
			puts("");
		}
	}
	sec = now_sec() - t0;
	printf("прогонов %d (%.1f/с), без кадра %d, сбоев %d; сеть %.1f мс (макс. %.1f), разбор %.1f мс; кодер %.1f к/с\n",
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
		return fprintf(stderr, "npuprobe МОДЕЛЬ СЕКУНД [КАДР.raw]\n"), 2;
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	cfg.gop_sec = 2;
	p->width = 1920;
	p->height = 1080;
	p->fps = 25;
	p->kbps = 2048;
	p->rot180 = 1;				/* как в vrec.conf: камера висит вверх ногами */
	if (hal_video_init())
		return 1;
	if (hal_vi_start(p))
		goto out;
	venc = hal_venc_create(p) == 0;
	if (!venc || hal_venc_start(p))
		goto stop;
	run = pthread_create(&th, NULL, drain, p) == 0;
	sleep(4);				/* экспозиция и баланс белого */
	{
		unsigned f0 = frames;

		sleep(2);
		printf("до сети: кодер %.1f к/с\n", (frames - f0) / 2.0);
	}
	if (hal_npu_init(argv[1]) || hal_npu_open(p))
		goto stop;
	rc = look(p, atof(argv[2]), 0.3f);
	if (argc > 3)
		dump(argv[3]);
	hal_npu_deinit();
	puts("-- повторный запуск сети");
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
	printf("готово: %s\n", rc ? "ОШИБКА" : "без ошибок");
	return rc != 0;
}
