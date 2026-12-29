/* memdump — dump a region of physical memory into a file.
 *
 * Needed to take a frame from the buffer of ANY application, including
 * the stock one, without interfering with its work: the buffer address is visible in
 * /proc/driver/vpu, and after that only the memory map is needed.
 *
 * This can't be done with dd from /dev/mem: the kernel gives such regions
 * only via mmap, and dd reads zero bytes with no sign of an error.
 *
 * Read only. Safe on top of stock.
 *
 *   memdump <physaddr> <length> <file>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

int main(int argc, char **argv)
{
	unsigned long addr, len;
	int fd;
	void *p;
	FILE *f;

	if (argc != 4) {
		fprintf(stderr, "usage: memdump <physaddr> <length> <file>\n");
		return 1;
	}
	addr = strtoul(argv[1], NULL, 0);
	len = strtoul(argv[2], NULL, 0);

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "/dev/mem: %s\n", strerror(errno));
		return 1;
	}
	p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, addr);
	if (p == MAP_FAILED) {
		fprintf(stderr, "mmap 0x%lx+0x%lx: %s\n", addr, len,
			strerror(errno));
		close(fd);
		return 1;
	}
	f = fopen(argv[3], "wb");
	if (!f) {
		fprintf(stderr, "%s: %s\n", argv[3], strerror(errno));
		munmap(p, len);
		close(fd);
		return 1;
	}
	fwrite(p, 1, len, f);
	fclose(f);
	printf("dumped 0x%lx..0x%lx -> %s\n", addr, addr + len, argv[3]);
	munmap(p, len);
	close(fd);
	return 0;
}
