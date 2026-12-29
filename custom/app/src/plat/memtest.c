/* Telling two hypotheses apart: (a) the kernel forbids mmap on /dev/mem, (b) the library sends
 * an unaligned offset. We try an aligned address and that very 0x438. */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <sys/mman.h>

static void try_map(off_t off, size_t len, const char *what)
{
    const int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { printf("  open(/dev/mem): %s\n", strerror(errno)); return; }
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, off);
    printf("  off=0x%-10lx len=%-6zu  %-28s %s\n", (unsigned long)off, len, what,
           p == MAP_FAILED ? strerror(errno) : "ok");
    if (p != MAP_FAILED) munmap(p, len);
    close(fd);
}

int main(void)
{
    printf("== /dev/mem: what can be mapped\n");
    try_map(0x438,      8960, "as the library sends it");
    try_map(0,          4096, "zero, aligned");
    try_map(0xa2580000, 4096, "start of mmz (certainly exists)");
    try_map(0x20000000, 4096, "SoC register area");
    puts("");
    puts("== ISP register addresses hard-coded in libispcore");
    try_map(0xe8400000, 8960,  "ispp_reg (first call)");
    try_map(0xe8500000, 40960, "second register block");
    return 0;
}
