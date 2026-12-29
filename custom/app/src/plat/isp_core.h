/*
 * isp_core.h — our own ISP on top of /dev/mem, bypassing libisp/libispcore.
 * The analysis of the scheme and the origin of the numbers are in the header of isp_core.c.
 */
#ifndef ISP_CORE_H
#define ISP_CORE_H

#include <stdint.h>

/* Map the ISP register block (0xe8400000, 0x3240). Calling it again is not an error. */
int isp_core_open(void);
void isp_core_close(void);

/* Upload the stock register tables and set the geometry. Maps by itself. */
int isp_core_init(uint32_t width, uint32_t height);

/* Don't apply the registers found by comparing snapshots (--no-extra-regs).
 * Needed to tell their effect apart from other changes. */
void isp_core_no_extra(int on);

/* Don't apply the gamma curve (--no-gamma). In a live stock the block
 * 0x690..0x890 is zero, although the table is taken from its Ispp_Init. */
void isp_core_no_gamma(int on);
void isp_core_no_curve3(int on);

/* Black-and-white mode (--mono) and tone compression (--drc). By default
 * colour is on, DRC is off. Set DRC before isp_core_start, black-and-white can be set on the fly too. */
void isp_core_mono(int on);

/* Frame mirroring by the sensor (bit 0 flip, bit 1 mirror): sets the Bayer pattern.
 * Before isp_core_start(); the sensor itself is mirrored by cv2003_flipmirror(). */
void isp_core_flipmirror(unsigned bits);
/* The same on a running ISP: the pattern is written to the register at once. Call from the thread that drives AE and AWB. */
void isp_core_flipmirror_live(unsigned bits);

/* 1 — the frame is rotated by 180°, the pattern starts with blue: statistics and balance
 * gains are arranged by position in the pattern, and red and blue are swapped there. */
int isp_core_blue_first(void);
void isp_core_drc(int on);

/* Separate U and V chroma gains in the RGB -> YUV matrix, 64 = 1.0. */
void isp_core_chroma_gain(unsigned u, unsigned v);

/* Noise reduction for the current gain (U.6, 64 = 1.0x). Call after isp_core_start and after every AE step. */
void isp_core_nr_by_gain(unsigned gain);

void isp_core_no_ispp(int on);
void isp_core_no_ispf(int on);
void isp_core_skip_range(uint32_t lo, uint32_t hi);

/* Geometry only: input, output and cropping. Requires the registers to be mapped already. */
int isp_set_geometry(uint32_t width, uint32_t height);

/* Start the pipeline — the stock Isp_PkgEnable. */
/* VI sync signal polarities from the sensor (the stock sensorDp_setAttribute2Isp).
 * get_attr is the get_sensor_attribute hook of the sensor driver; NULL is allowed.
 * For cv2003 the step is empty: it answers -1 to "VI_POL". */
int isp_set_vi_pol(int (*get_attr)(char *name, uint32_t *value));

int isp_core_start(void);

/* Access to a single register: for probes and debugging.
 * read returns 0 if the registers are not mapped or the offset is out of range. */
uint32_t isp_core_read(uint32_t off);
int isp_core_write(uint32_t off, uint32_t val);

#endif /* ISP_CORE_H */

/* Allocate the "isp" pool via libvmm and pass the driver the frame and
 * statistics buffer (ioctl 0x40016920). Without this the first ISP interrupt crashes
 * the kernel in ispf_get_stat. ispfd is an open /dev/isp. */
int isp_core_alloc_bufs(int ispfd, unsigned frames);

/* One turn of the ISP duty cycle: fetch the statistics (0x80786905) and
 * release them (0x40016911). The statistics command is the only place
 * from which the driver calls triBuf_switch_out, i.e. without it the triple
 * buffer rings do not rotate and the pipeline stalls. Stock runs this
 * from its thread via API_ISP_Run. */
int isp_core_run_once(int ispfd);
