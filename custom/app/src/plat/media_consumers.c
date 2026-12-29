/* Opening the frame consumers: media_process, encoder, JPEG, BGM.
 *
 * WHY. The trace of a working stock (822 frames, zero overflows) against
 * ours (6 frames, a reset every 40 ms) showed exactly one substantial
 * difference: before the start stock opens four devices that we
 * did not open at all.
 *
 *   [MEDIA] fh_media_open   media_process open success
 *   [VPU]   vpu_hook_drv_open
 *   [VENC]  hhe_open        hhe open success!
 *   [JPEG]  jpeg_open       jpeg open success
 *   [BGM]   bgm_open        bgm open success
 *
 * This ties in with the analysis of vpu_check_idle (isp.ko 0x160c4): it
 * comes down to media_object_is_buf_used (media_process.ko 0x76fc),
 * which walks the buffer's CONSUMER LIST and asks each one
 * "is it busy". If there are no consumers at all, there is nobody to take the frame —
 * the buffer is not released, and the pipeline falls into overflow.
 *
 * The same set of devices was independently confirmed by the analysis of the stock
 * FH_SYS_Init a year ago (see isp_ioctl_shim.c): "After FH_SYS_Init
 * only media_process, enc, jpeg and bgm are open".
 *
 * ABOUT THE ORDER. Project memory records a strict rule: open
 * /dev/media_process ONLY after configuring the encoder, otherwise GET_SYS_SIZE
 * crashes the kernel. The stock trace opens it first — and there is no
 * contradiction here. Both handler functions (fh_media_open 0x3888 in
 * media_process.ko and hhe_open 0x156c4 in enc.ko) are built the same way:
 * they keep a reference count and really open the driver only when the
 * count goes to 1. So the trace shows the open() itself, while the rule is about
 * the moment of the encoder's ioctl CONFIGURATION (GET_SYS_SIZE, SET_SYS_ADDR), which
 * does not get into the trace. Here we only open, we don't configure the encoder,
 * so the rule is not violated.
 *
 * IMPORTANT: if encoder configuration is ever added to this module,
 * the order will have to be revised — see memory st426-venc-device-order.
 */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

#include "media_consumers.h"

/* The order is exactly as in the stock trace. media_process first: it holds
 * the consumer list that the others attach to. */
static const char *const dev_names[MEDIA_CONS_COUNT] = {
	"/dev/media_process",
	"/dev/enc",
	"/dev/jpeg",
	"/dev/bgm",
};

/* /dev/media_process must be closed LAST, after /dev/isp.
 *
 * Its last close frees the whole object table (media_object_exit), while the VPU driver holds pointers into
 * it until its own close and on every frame, right in the interrupt, calls a function through them
 * (vpu_check_idle -> media_object_is_buf_used). If the memory has been reused — panic. Verified on the camera
 * 2026-12-27: the kernel crashed between closing media_process and closing /dev/isp.
 *
 * On abnormal termination (kill -9, out of memory) the kernel closes the files, in ascending number order, while
 * media_process is opened first. So its number is deliberately higher than the others. */
#define MEDIA_FD_MIN 250

static int fds[MEDIA_CONS_COUNT] = { -1, -1, -1, -1 };

/* Opens just /dev/media_process. Call BEFORE the first open of /dev/isp.
 *
 * The first open of media_process calls media_object_init, which zeroes the whole
 * object table. The VPU object (number 2) is created by the first open of /dev/isp, and
 * if media_process is opened after it, the VPSS channels disappear from the table:
 * frames flow, but binding to the encoder answers 0x81014102. */
int media_process_open(void)
{
	if (fds[MEDIA_CONS_MEDIA] < 0) {
		int fd = open(dev_names[MEDIA_CONS_MEDIA], O_RDWR);
		int high = fd < 0 ? -1 : fcntl(fd, F_DUPFD, MEDIA_FD_MIN);

		if (high >= 0) {
			close(fd);
			fd = high;
		}
		fds[MEDIA_CONS_MEDIA] = fd;
	}
	if (fds[MEDIA_CONS_MEDIA] < 0)
		fprintf(stderr, "%s: %s\n", dev_names[MEDIA_CONS_MEDIA],
			strerror(errno));
	return fds[MEDIA_CONS_MEDIA] < 0 ? -1 : 0;
}

/* Opens all frame consumers.
 *
 * Returns the number successfully opened. Failure on a single device
 * is NOT considered an error: not all four are required for a frame
 * to pass, and which one will turn out to be needed is exactly what we are finding out. So
 * we open what we can and report on each. */
int media_consumers_open(void)
{
	int opened = 0;
	int i;

	puts("\n-- потребители кадра --");
	media_process_open();
	for (i = 0; i < MEDIA_CONS_COUNT; i++) {
		if (fds[i] >= 0)
			continue;	/* already open */

		fds[i] = open(dev_names[i], O_RDWR);
		if (fds[i] < 0) {
			printf("  %-20s не открылся: %s\n",
			       dev_names[i], strerror(errno));
			continue;
		}
		printf("  %-20s открыт, fd=%d\n", dev_names[i], fds[i]);
		opened++;
	}
	return opened;
}

/* Closes all consumers, media_process last. Call after closing /dev/isp. Safe to call again. */
void media_consumers_close(void)
{
	int i;

	for (i = MEDIA_CONS_COUNT - 1; i >= 0; i--) {
		if (fds[i] >= 0) {
			close(fds[i]);
			fds[i] = -1;
		}
	}
}

/* Descriptor of a single device: -1 if not open. */
int media_consumers_fd(enum media_consumer which)
{
	if (which < 0 || which >= MEDIA_CONS_COUNT)
		return -1;
	return fds[which];
}
