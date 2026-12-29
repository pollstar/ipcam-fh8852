/*
 * vpss_core.h — own VPSS on top of /dev/isp, bypassing libdsp.
 * Where the commands come from and why the order is mandatory is in the header of vpss_core.c.
 */
#ifndef VPSS_CORE_H
#define VPSS_CORE_H

#include <stdint.h>

/* There are five channels: the driver checks chn > 4 (stock 0x3349c4, 0x334f38). */
#define VPSS_MAX_CHN 4

/* Open /dev/isp: on stock VPSS lives on the same device as the ISP. */
int vpss_open(void);
void vpss_close(void);

/* The whole memory bring-up, like FH_VPSS_SysInitMem on stock: system, then
 * the buffers of all used channels. Call FIRST: until system memory is
 * given to the driver, the channel context is zero and set_chn_attr crashes the kernel. */
int vpss_init_mem_all(void);

/* The memory bring-up steps separately — for step-by-step testing. */
int vpss_sys_init_mem(void);
int vpss_get_chn_capality(unsigned chn, uint32_t out[2]);
int vpss_query_use_cache(uint32_t *use_cache);
int vpss_chn_init_mem(unsigned chn, uint32_t cap0, uint32_t cap1, int use_cache);

/* Input: sizes from the sensor. Both must be even and greater than 15. */
int vpss_set_vi_attr(uint32_t width, uint32_t height);

/* Channel: attributes -> enable -> open -> output mode. */
int vpss_set_chn_attr(unsigned chn, uint32_t width, uint32_t height);
int vpss_enable(unsigned chn);
int vpss_open_chn(unsigned chn);
/* Channel output modes. The numbers are indices into the name table from .rodata of isp.ko
 * (0x1aac0, stride 10 bytes); the bounds are confirmed by the cmp #1 and cmp #5 checks
 * in vpu_set_chn_size_and_vomode (0x11658). */
#define VPSS_VO_BLK      0u
#define VPSS_VO_SCAN     1u
#define VPSS_VO_TILE192  2u
#define VPSS_VO_TILE224  3u
#define VPSS_VO_TILE256  4u
#define VPSS_VO_RGB888   5u
#define VPSS_VO_YUYV     6u

/* Set the channel output mode (nr=164). The name is deceptive: the command calls
 * vpu_set_chn_size_and_vomode, and that calls vpu_set_chn_output and
 * vpu_loopbuf_init_cfg, that is, it configures the channel output and its ring
 * buffer. Without it the channel is open but the ring is not configured. */
int vpss_set_vo_mode(unsigned chn, uint32_t mode);

/* Ready frame: what the driver reports about it. The reply has more fields, here are
 * only those whose purpose is confirmed by comparison with the channel buffer. */
struct vpss_frame {
	uint32_t index;		/* the same one to be returned in vpss_release_frame */
	uint32_t paddr;		/* luma */
	uint32_t paddr_c;	/* chroma */
	uint32_t width;
	uint32_t height;
	uint32_t planes;	/* number of planes: 1, or 4 with format 5 */
	uint32_t format;	/* format code from [channel+0x274] */
};

/* Take a frame (wait no longer than timeout_ms) and return the buffer to the hardware.
 * Without the return the buffer stays busy and the input overflows. */
int vpss_get_frame(unsigned chn, unsigned timeout_ms, struct vpss_frame *out);
int vpss_release_frame(unsigned chn, uint32_t index);

/* Luma frame of channel 0 downscaled 8 times — input for bgm.ko. The VPU writes it itself, the driver
 * allocates the buffers (three, in rotation) with the channel. Waits for the NEXT frame, up to a second; no need to return the buffer. */
struct vpss_luma {
	uint32_t w, h, stride;
	uint32_t paddr;
	uint64_t pts;
};
int vpss_get_bgm(struct vpss_luma *out);

/* Read the input attributes. The side effect this is needed for:
 * in doing so the driver unfreezes the video (vpu_unfreeze_video) — clears
 * flag [group+0x318] and enables the open channels. Stock calls it regularly.
 * out may be NULL. */
int vpss_get_vi_attr(uint32_t out[3]);

/* Distortion correction — turn off (nr=185). Pass the real width and
 * height: the driver rejects zero width even with correction off. */
int vpss_set_ldc_off(unsigned w, unsigned h);

/* Channel frame rate (nr=120): num frames per den seconds. The driver rejects zero in either
 * of the two numbers. */
int vpss_set_frm_ctrl(unsigned chn, unsigned num, unsigned den);

/* Frame control setting (nr=164). Stock calls it after opening the channel. */
int vpss_get_frm_ctrl(uint32_t out[2]);

/* Mean frame brightness (ycmean). The order is mandatory: open, then get —
 * get refuses while the mode is not open. Stock calls get regularly. */
int vpss_open_ycmean(void);
void vpss_close_ycmean(void);
int vpss_get_ycmean(uint32_t out[7]);

/*
 * Graphics layer (GOSD, "logo" in vendor terms): the VPU itself blends a picture from
 * memory into the output frame of a channel, so it gets into everything taken from the
 * channel — both H.264 and JPEG. There are four layers for the whole VPU (idx 0..3), each
 * is bound to one channel. Analysis — header of vpss_set_chn_gosd in vpss_core.c.
 */
struct vpss_gosd {
	uint32_t enable;
	uint32_t paddr;		/* physical address of the picture (libvmm) */
	uint32_t width, height;	/* pixels */
	uint32_t x, y;		/* in the channel frame; the hardware takes even values */
	uint32_t bpp;		/* 0 or 16 — ARGB1555; 1, 2, 4 — palette indices */
};
/* Bytes per picture line: at 16 bits — width * 2 aligned to 8. */
uint32_t vpss_gosd_stride(uint32_t width, uint32_t bpp);
int vpss_set_chn_gosd(unsigned chn, unsigned idx, const struct vpss_gosd *g);

/* Layer palette: the first n colors (up to 16), the rest are zeros. */
int vpss_set_gosd_palette(unsigned chn, unsigned idx, const uint32_t *argb, unsigned n);

/* Wind down the channel: close and disable. Errors are ignored — this is the exit path. */
void vpss_chn_down(unsigned chn);

#endif /* VPSS_CORE_H */
