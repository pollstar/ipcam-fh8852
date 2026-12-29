/*
 * framegrab.c — dump a frame from a VPU channel buffer into a file.
 *
 * Why. The driver counters say the ISP has processed a frame, and reading
 * individual words via devmem shows data in the buffer that looks like
 * a picture. To be sure for good, the frame has to be seen whole:
 * the eye tells noise from an image at once, while four words
 * can't.
 *
 * We don't guess the buffer address: the probe itself prints it
 * (vpu-ch-0 paddr), and the ISP keeps it in VPU register 0x1350 — where
 * vpu_set_chn_addr puts it (isp.ko 0x145e4).
 *
 * Format: NV12 (luma plane, then interleaved chroma) —
 * this is how the hardware lays it out, judging by the address pair 0x1350/0x1354 and
 * the common line stride 0x1358.
 *
 *   framegrab <physaddr> <width> <height> <file>
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

int main(int argc, char **argv)
{
	if (argc != 5) {
		fprintf(stderr, "usage: %s <physaddr> <width> <height> <file>\n"
				"example: %s 0xa2888000 1920 1080 /mnt/sdcard/f.nv12\n",
			argv[0], argv[0]);
		return 2;
	}

	unsigned long phys = strtoul(argv[1], NULL, 0);
	unsigned long w = strtoul(argv[2], NULL, 0);
	unsigned long h = strtoul(argv[3], NULL, 0);
	const char *out = argv[4];

	/* The hardware aligns the buffer height upwards (our channel is declared as
	 * 1920x1088), and the chroma lies after it, not after the visible part.
	 * So we map with a margin: one and a half heights with alignment. */
	unsigned long aligned_h = (h + 15) & ~15UL;
	size_t len = (size_t)w * aligned_h * 3 / 2;

	int fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		perror("/dev/mem");
		return 1;
	}

	/* mmap requires page alignment; the buffer address is aligned to
	 * 64 KiB (libvmm allocates it that way), so no offset is needed. */
	void *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, phys);
	if (p == MAP_FAILED) {
		perror("mmap");
		close(fd);
		return 1;
	}

	FILE *f = fopen(out, "wb");
	if (!f) {
		perror(out);
		munmap(p, len);
		close(fd);
		return 1;
	}

	/* We write exactly the visible part: lines of w bytes, h of them — from the buffer,
	 * where a line takes w (stride 0x1358 equals the width, no padding). */
	const uint8_t *y = p;
	for (unsigned long i = 0; i < h; i++)
		fwrite(y + i * w, 1, w, f);
	const uint8_t *c = y + (size_t)w * aligned_h;
	for (unsigned long i = 0; i < h / 2; i++)
		fwrite(c + i * w, 1, w, f);

	fclose(f);

	/* A short summary as well: it shows whether this is a frame or emptiness without
	 * even opening the file. */
	unsigned long sum = 0, mn = 255, mx = 0;
	for (size_t i = 0; i < (size_t)w * h; i += 97) {
		uint8_t v = y[i];
		sum += v;
		if (v < mn) mn = v;
		if (v > mx) mx = v;
	}
	printf("captured %lux%lu to %s\n", w, h, out);
	printf("luma: from %lu to %lu, mean %lu\n", mn, mx,
	       sum / (((size_t)w * h + 96) / 97));
	if (mn == mx)
		puts("all samples are equal: this is a solid fill, not a picture");

	munmap(p, len);
	close(fd);
	return 0;
}
