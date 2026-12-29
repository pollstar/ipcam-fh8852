/*
 * nnaprobe.c — the network on /dev/nna step by step, on pictures from a file. vrec need not be stopped:
 * the video pipeline is not touched, only about 4.1 MB of free video memory is needed.
 *
 *   custom/tools/build.sh nnaprobe
 *   nnaprobe info  MODEL               open, parse the file, compute memory; no network is created
 *   nnaprobe init  MODEL               create the graph, load the weights, tear down
 *   nnaprobe run   MODEL FRAME...      run frames (raw w*h*4), the result goes to FRAME.out
 *
 * custom/tools/nna_post.py prepares the frames and parses the result. Take each next step only
 * if the previous one passed; driver errors are in dmesg and /proc/driver/trace.
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nna_core.h"

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
				  const char *name);

#define RUNS 5

static double ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static int load(const char *path, uint32_t virt, uint32_t len)
{
	uint8_t buf[16384], *d = (uint8_t *)(uintptr_t)virt;
	FILE *f = fopen(path, "rb");
	uint32_t got = 0;
	size_t k;

	if (!f)
		return -1;
	while (got < len && (k = fread(buf, 1, len - got < sizeof buf ? len - got : sizeof buf, f)) > 0) {
		memcpy(d + got, buf, k);
		got += k;
	}
	fclose(f);
	return got == len ? 0 : -1;
}

static int run(const struct nna_net *net, char **files, int cnt)
{
	uint32_t in[3], len = net->w * net->h * net->ch;

	if (buffer_malloc_withname(in, len, 0x400, "nna-in")) {
		fprintf(stderr, "no video memory for the frame\n");
		return -1;
	}
	for (int i = 0; i < cnt; i++) {
		if (load(files[i], in[1], len)) {
			fprintf(stderr, "%s: a file of %u bytes is required\n", files[i], (unsigned)len);
			return -1;
		}
		for (int r = 0; r < RUNS; r++) {
			const uint8_t *out;
			double t = ms();

			if (nna_submit(in[0], i * RUNS + r + 1) || nna_get(&out))
				return -1;
			printf("%s: run %d, %.1f ms\n", files[i], r, ms() - t);
			if (r == RUNS - 1) {
				char name[256];
				FILE *f;
				static uint8_t copy[256 * 1024];
				uint32_t k = net->post_size < sizeof copy ? net->post_size : sizeof copy;

				memcpy(copy, out, k);
				snprintf(name, sizeof name, "%s.out", files[i]);
				if (!(f = fopen(name, "wb")) || fwrite(copy, 1, k, f) != k)
					fprintf(stderr, "%s: not written\n", name);
				if (f)
					fclose(f);
			}
			if (nna_release())
				return -1;
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct nna_net net;
	int rc = 1, mp;

	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc < 3 || (strcmp(argv[1], "run") == 0 && argc < 4)) {
		fprintf(stderr, "nnaprobe info|init MODEL | run MODEL FRAME...\n");
		return 2;
	}
	/* Open first, close last: it holds the object table the others refer to. */
	mp = open("/dev/media_process", O_RDWR | O_CLOEXEC);
	if (mp < 0 || nna_open())
		goto out;
	printf("result buffers: %d\n", nna_post_bufs());
	if (nna_load(argv[2], &net))
		goto out;
	printf("network type %u, input %ux%ux%u, result %u B; video memory: network %u + result %u + frame %u = %u B\n",
	       (unsigned)net.type, (unsigned)net.w, (unsigned)net.h, (unsigned)net.ch, (unsigned)net.post_size,
	       (unsigned)net.main_size, (unsigned)net.post_total, (unsigned)(net.w * net.h * net.ch),
	       (unsigned)(net.main_size + net.post_total + net.w * net.h * net.ch));
	if (strcmp(argv[1], "info") == 0) {
		rc = 0;
		goto out;
	}
	if (nna_up())
		goto out;
	printf("graph created, weights loaded\n");
	rc = strcmp(argv[1], "run") ? 0 : run(&net, argv + 3, argc - 3) != 0;
out:
	nna_down();
	if (mp >= 0)
		close(mp);
	printf("done: %s\n", rc ? "ERROR" : "no errors");
	return rc;
}
