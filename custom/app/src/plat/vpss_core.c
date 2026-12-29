/*
 * vpss_core.c — own VPSS on top of /dev/isp, bypassing libdsp.
 *
 * Why: libdsp.so sends VPSS commands with type 'V' to its own descriptor, while the driver
 * on this camera (V1.1.1 17.0.1) knows them only with type 'i' (0x69) on /dev/isp.
 * Hence the refusal 0x80094081 on FH_VPSS_SetViAttr and the kernel oops after it. Stock does
 * not open any separate VPSS device: fh_vpu_init (0x336eb8)
 * opens /dev/isp and puts the descriptor in [global+0]. All 56 stock VPSS
 * commands have type 'i', and their numbers are 100 higher than the library ones.
 *
 * Everything below is taken from the disassembly of the stock ipcam (doc/disasm), addresses
 * are given for each command. Memory is via libvmm (buffer_malloc_withname),
 * as on stock: libvmm is a thin wrapper over /dev/vmm and has nothing to do with
 * libdsp.
 *
 * THE ORDER IS MANDATORY. vpu_set_chn_attr in the driver (0x11e5c) addresses the context
 * as [global+0x104] + 7056*chn + 800 + 1888*field. Until sys_init_mem has given
 * the driver the system buffer, the base is zero, and ldr r2,[r4,#640] goes through garbage —
 * exactly the oops (Code: ... e5942280) already caught on this camera.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include "vpss_core.h"

/* Commands. Encoding _IOWR('i', nr, size) — verified by analyzing stock:
 * movw/movt before each ioctl call give the ready 32-bit number. */
#define VPSS_QUERY_SYS_MEM  0xc0046966u /* nr=102,  4 B — FH_VPSS_QuerySysMem  0x33489c */
#define VPSS_SYS_INIT_MEM   0xc00c6964u /* nr=100, 12 B — FH_VPSS_SysInitMem   0x334b7c */
#define VPSS_QUERY_CHN_MEM  0xc0106967u /* nr=103, 16 B — FH_VPSS_QueryChnMem  0x334900 */
#define VPSS_CHN_INIT_MEM   0xc0186968u /* nr=104, 24 B — FH_VPSS_ChnInitMem   0x33497c */
#define VPSS_SET_VI_ATTR    0xc0f4696au /* nr=106, 244 B — FH_VPSS_SetViAttr   0x333c44 */
#define VPSS_SET_CHN_ATTR   0xc00c696cu /* nr=108, 12 B — FH_VPSS_SetChnAttr   0x334f38 */
#define VPSS_ENABLE         0xc0046971u /* nr=113,  4 B — FH_VPSS_Enable       0x334cac */
/* nr=107, 12 B — read the input attributes. THE SIDE EFFECT MATTERS: the handler
 * (isp.ko 0xa9a0), after vpu_get_vi_attr, UNCONDITIONALLY calls vpu_unfreeze_video
 * (0x10870), which clears the freeze flag [group+0x318] and enables all
 * open channels via vpu_set_chn_enable(1).
 *
 * While [+0x318] is set, the PIC_START branch of the interrupt handler (0x129e4)
 * does NOT update the current buffer index [+0x180], so the frame has nowhere to go.
 * Stock sends this command constantly (55 times in 30 s), we never sent it once. */
#define VPSS_GET_VI_ATTR    0xc00c696bu
/* nr=121, 8 B — vpu_get_frm_ctrl_cfg (0x15da0): the read paired with nr=120,
 * that is, the same pair of half-words "frames / seconds".
 * The number was found by following the binary search in the dispatcher (0x922c): the block with the
 * function call is reachable only with cmd strictly between 0xc0086978 and 0xc008697a.
 * The previous analysis assigned number 0xc00869a4 (nr=164) to the function — that one
 * is actually answered by vpu_usr_set_vomode (0x12380), and it was what returned
 * 0x80094007, which I first took for a refusal to read the frame rate. */
#define VPSS_GET_FRM_CTRL   0xc0086979u
/* The ycmean family — mean frame brightness. CORRECTION of the previous analysis:
 * 0xc00469a5 is NOT vpu_disable but vpu_open_ycmean. The error was that
 * branch 0xac04 (where `bne` from 0x90cc leads) is the refusal 0x80094087, not
 * the handler; the real vpu_disable is at 0xac10 and answers nr=114,
 * which is defined below anyway.
 *
 *   nr=165 vpu_open_ycmean   (0x90d0 -> 0xf428)
 *   nr=166 vpu_close_ycmean  (0x9ec8 -> 0xf518)
 *   nr=128 vpu_get_ycmean_frame (0x9da4 -> 0xfd44), 28 B out
 *
 * get_ycmean_frame refuses while [group+0x248] != 1, and that field is set
 * precisely by open_ycmean. So the order is mandatory: open first. */
#define VPSS_OPEN_YCMEAN    0xc00469a5u
#define VPSS_CLOSE_YCMEAN   0xc00469a6u
#define VPSS_GET_YCMEAN     0xc01c6980u
/* nr=185, 16 B — vpu_set_ldc_cfg (0x108d4): lens distortion correction.
 * The layout is taken from the function's checks and confirmed by its own error
 * message: the driver named the field and the range itself.
 *   arg[0] — enable flag; 0 and 1 are allowed, more -> refusal (0x10a44),
 *   arg[1] — WIDTH, from 20 to [dev+0x140]; checked EVEN when arg[0]==0,
 *            so zero is not allowed here: "bLdc w:0,need:[20~1920]",
 *   arg[2] — height, at most [dev+0x144],
 *   arg[3] — correction strength, at most 1000.
 * Stock sends it twice. */
#define VPSS_SET_LDC_CFG    0xc01069b9u
/* nr=120, 8 B — vpu_set_frm_ctrl_cfg (0x15a74): frame rate limit.
 *   arg[0] — channel number, checked against [global+0x4c] - 1,
 *   arg[1] — a PACKED PAIR OF HALF-WORDS, not a single number:
 *            the low one (uxth) is the numerator, the number of frames,
 *            the high one (lsr 16) is the denominator, seconds.
 * The upper bound of the numerator is 600 * denominator (0x15ae4: mul 600).
 * This is where "frame count:0,need:[1~0]" came from with both zeros:
 * denominator 0 zeroed the bound too. The channel must already be configured:
 * with [channel+0x284] == 0 branch 0x15d1c answers with a refusal. */
#define VPSS_SET_FRM_CTRL   0xc0086978u
#define VPSS_DISABLE        0xc0046972u /* nr=114 */
#define VPSS_OPEN_CHN       0xc0046973u /* nr=115 */
#define VPSS_CLOSE_CHN      0xc0046974u /* nr=116 */
#define VPSS_GET_CHN_CAP    0xc00c698eu /* nr=142, 12 B — FH_VPSS_GetChnCapality 0x334810 */
#define VPSS_QUERY_USE_CACHE 0xc00469b5u /* nr=181, 4 B — FH_VPSS_QueryUseCache 0x334870 */
#define VPSS_SET_VO_MODE    0xc00869a4u /* nr=164,  8 B */
#define VPSS_GET_CHN_FRAME  0xc0686970u /* nr=112, 104 B — FH_VPSS_GetChnFrame_Ex 0x333e90 */
#define VPSS_GET_BGM_DATA   0xc02069a0u /* nr=160,  32 B — FH_VPSS_GetBGMData, vpu_get_bgm_data in isp.ko */
#define VPSS_UNLOCK_FRAME   0xc0086976u /* nr=118,   8 B — FH_VPSS_UnlockChnFrameAdv 0x334518 */

/* From libvmm. There is no header in the SDK, the signature and layout are taken from the code of the
 * library itself: buffer_malloc_withname (0x10c0) calls FH_SYS_VmmAllocEx with (r0+4)
 * and appends the size at [r0+8], and does not touch the first word at all —
 * the caller fills it (it is the field for the virtual address, which is
 * obtained by a separate mmap). FH_SYS_VmmAllocEx (0x1488) returns exactly
 * one word — the physical address.
 *
 * The driver itself said which is which: vpu_create_grp (isp.ko 0xd19c) takes three
 * words (ldm r7, {r0,r1,r2}) and calls ioremap(r0, r2). So the FIRST word is
 * the physical address, the third the size. This also agrees with observation: between
 * runs the first word is constant (0xa2580000 for vpu-sys) while the second wanders,
 * as a mapping address should.
 *
 * Stock reads only the first two words from the buffer ([sp+32], [sp+36]), and passes the driver
 * the requested size, not the returned one — we do the same.
 *
 * The cached variant is shifted by a word (0x1080: (r0+8), size at [r0+12]) —
 * it has one more field in front. So that one structure suits both, we keep
 * a margin and read the fields according to the variant returned. */
struct vmm_buf {
	unsigned long paddr;	/* physical address; the driver passes it to ioremap */
	unsigned long uaddr;	/* mapping into the process, filled by the library */
	unsigned long size;	/* size appended by the library */
	unsigned long spare;	/* in the cached variant the fields are shifted by a word */
};
extern int buffer_malloc_withname(struct vmm_buf *out, unsigned long size,
				  unsigned long align, const char *name);
extern int buffer_malloc_withname_cached(struct vmm_buf *out, unsigned long size,
					 unsigned long align, const char *name);

static int vpss_fd = -1;

/* Stock aligns both buffers to 8 (mov r2, #8 before both calls). */
#define VMM_ALIGN 8

/* Tracing of the command sequence: enabled by VPSS_TRACE=1 in the environment.
 * Needed to compare the ORDER of calls with stock — register values are already
 * compared and match, the discrepancy has to be looked for in the sequence. */
static int vpss_trace = -1;

static int vpss_ioctl(unsigned long cmd, void *arg, const char *what)
{
	int r;

	if (vpss_trace < 0)
		vpss_trace = getenv("VPSS_TRACE") != NULL;
	if (vpss_trace)
		printf("ioctl: nr=%-3lu %-18s cmd=0x%08lx\n",
		       (cmd >> 8) & 0xff, what, cmd);

	errno = 0;
	r = ioctl(vpss_fd, cmd, arg);
	if (r != 0) {
		/* The driver returns MPP codes (0x8009xxxx) straight from ioctl.
		   Such a value does not fit into errno, so we print
		   both the returned number itself and errno separately. */
		fprintf(stderr, "VPSS %s (cmd 0x%08lx): returned %d (0x%08x), errno %d (%s)\n",
			what, cmd, r, (unsigned)r, errno,
			errno ? strerror(errno) : "not set");
		return -1;
	}
	return 0;
}

int vpss_open(void)
{
	vpss_fd = open("/dev/isp", O_RDWR);
	if (vpss_fd < 0) {
		fprintf(stderr, "VPSS: /dev/isp: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

void vpss_close(void)
{
	if (vpss_fd >= 0) {
		close(vpss_fd);
		vpss_fd = -1;
	}
}

/* System memory. Stock: QuerySysMem -> buffer_malloc_withname("vpu-sys")
 * -> SysInitMem{vaddr, paddr, size}. The buffer name is taken from .rodata 0x54128c. */
int vpss_sys_init_mem(void)
{
	unsigned long need = 0;
	struct vmm_buf buf;
	unsigned long arg[3];

	if (vpss_ioctl(VPSS_QUERY_SYS_MEM, &need, "query_sys_mem") != 0)
		return -1;
	printf("VPSS: the system needs %lu B (%lu KiB)\n", need, need / 1024);
	if (need == 0) {
		fprintf(stderr, "VPSS: the driver asks for 0 B, rejected\n");
		return -1;
	}

	memset(&buf, 0, sizeof buf);
	if (buffer_malloc_withname(&buf, need, VMM_ALIGN, "vpu-sys") != 0) {
		fprintf(stderr, "VPSS: failed to allocate system memory\n");
		return -1;
	}
	printf("VPSS: vpu-sys paddr=0x%08lx uaddr=0x%08lx size=%lu\n",
	       buf.paddr, buf.uaddr, buf.size);

	/* The first two words of the buffer as they are, then the REQUESTED size: stock
	 * passes precisely that ([sp+4]), not what the library appended. */
	arg[0] = buf.paddr;
	arg[1] = buf.uaddr;
	arg[2] = need;
	return vpss_ioctl(VPSS_SYS_INIT_MEM, arg, "sys_init_mem");
}

/* Channel capacity. The driver returns two words — stock takes them as the sizes of the
 * channel buffer and passes them on to chn_init_mem (0x334c74..0x334c88:
 * both words zero means "channel not needed", such a one is skipped). */
int vpss_get_chn_capality(unsigned chn, uint32_t out[2])
{
	uint32_t arg[3] = { chn, 0, 0 };

	if (vpss_ioctl(VPSS_GET_CHN_CAP, arg, "get_chn_capality") != 0)
		return -1;
	out[0] = arg[1];
	out[1] = arg[2];
	return 0;
}

/* The same, but without complaints to stderr: when walking the channels a refusal is expected and means
 * only that the channels have run out. */
static int vpss_get_chn_capality_quiet(unsigned chn, uint32_t out[2])
{
	uint32_t arg[3] = { chn, 0, 0 };

	if (ioctl(vpss_fd, VPSS_GET_CHN_CAP, arg) != 0)
		return -1;
	out[0] = arg[1];
	out[1] = arg[2];
	return 0;
}

/* Cacheability. The driver answers with one word: non-0 — take a cached buffer. */
int vpss_query_use_cache(uint32_t *use_cache)
{
	uint32_t v = 0;

	if (vpss_ioctl(VPSS_QUERY_USE_CACHE, &v, "query_use_cache") != 0)
		return -1;
	*use_cache = v;
	return 0;
}

/* Channel memory. Stock (0x33497c):
 *   sprintf(name, "%s-%d", "vpu-ch", chn)      names from .rodata 0x5411e8/0x50c468
 *   chn > 4 -> refusal
 *   QueryChnMem{chn, cap0, cap1} -> the size comes in the fourth word
 *   cached ? buffer_malloc_withname_cached : buffer_malloc_withname
 *   ChnInitMem{chn, vaddr, paddr, size, cap0, cap1}
 * The last two words are those cap0/cap1 from GetChnCapality, they pass
 * straight through the whole chain (r9/r7 in stock live from entry to the last str). */
int vpss_chn_init_mem(unsigned chn, uint32_t cap0, uint32_t cap1, int use_cache)
{
	char name[32];
	uint32_t q[4] = { chn, cap0, cap1, 0 };
	struct vmm_buf buf;
	uint32_t arg[6];
	int rc;

	if (chn > VPSS_MAX_CHN) {
		fprintf(stderr, "VPSS: channel %u is outside 0..%u\n",
			chn, VPSS_MAX_CHN);
		return -1;
	}
	snprintf(name, sizeof name, "%s-%d", "vpu-ch", chn);

	if (vpss_ioctl(VPSS_QUERY_CHN_MEM, q, "query_chn_mem") != 0)
		return -1;
	printf("VPSS: channel %u needs %u B (%u KiB)\n", chn, q[3], q[3] / 1024);
	if (q[3] == 0) {
		fprintf(stderr, "VPSS: the driver asks for 0 B for channel %u, rejected\n", chn);
		return -1;
	}

	memset(&buf, 0, sizeof buf);
	rc = use_cache
		? buffer_malloc_withname_cached(&buf, q[3], VMM_ALIGN, name)
		: buffer_malloc_withname(&buf, q[3], VMM_ALIGN, name);
	if (rc != 0) {
		fprintf(stderr, "VPSS: failed to allocate memory of channel %u\n", chn);
		return -1;
	}
	printf("VPSS: %s paddr=0x%08lx uaddr=0x%08lx size=%lu%s\n",
	       name, buf.paddr, buf.uaddr, buf.size,
	       use_cache ? " (cached)" : "");

	arg[0] = chn;
	arg[1] = (uint32_t)buf.paddr;
	arg[2] = (uint32_t)buf.uaddr;
	arg[3] = q[3];
	arg[4] = cap0;
	arg[5] = cap1;
	return vpss_ioctl(VPSS_CHN_INIT_MEM, arg, "chn_init_mem");
}

/* Full memory bring-up, like FH_VPSS_SysInitMem on stock: system, then a loop
 * over channels 0..4 — whichever has zero capacity is skipped. */
int vpss_init_mem_all(void)
{
	uint32_t use_cache = 0;
	unsigned chn;

	if (vpss_sys_init_mem() != 0)
		return -1;
	if (vpss_query_use_cache(&use_cache) != 0)
		return -1;
	printf("VPSS: channel buffers are %s\n",
	       use_cache ? "cached" : "uncached");

	/* How many channels there really are is set by the driver configuration: it checks the
	 * number against [global+0x4c]-1 (vpu_chn_get_capacity, isp.ko 0x7c24), not against a
	 * constant. On this camera 0..2 are accepted, the third gets EINVAL.
	 * So a get_chn_capality refusal is not an error but the end of the list: the driver itself
	 * reports where the channels ended. */
	for (chn = 0; chn <= VPSS_MAX_CHN; chn++) {
		uint32_t cap[2] = { 0, 0 };

		if (vpss_get_chn_capality_quiet(chn, cap) != 0) {
			printf("VPSS: %u channels in total (the driver rejected %u)\n",
			       chn, chn);
			break;
		}
		if (cap[0] == 0 || cap[1] == 0) {
			printf("VPSS: channel %u is not used (%ux%u)\n",
			       chn, cap[0], cap[1]);
			continue;
		}
		printf("VPSS: channel %u capacity %ux%u\n", chn, cap[0], cap[1]);
		if (vpss_chn_init_mem(chn, cap[0], cap[1], use_cache != 0) != 0)
			return -1;
	}
	return 0;
}

/* Input. The buffer is 244 bytes, only the first two words are significant (0x333c44:
 * lr=[r2+0]->[sp+12], r0=[r2+4]->[sp+16], the rest is not touched).
 * The vpu_set_vi_attr driver function (0x11904) requires both to be > 15 and even. */
int vpss_set_vi_attr(uint32_t width, uint32_t height)
{
	uint32_t arg[244 / 4];

	if (width <= 15 || height <= 15 || (width & 1) || (height & 1)) {
		fprintf(stderr, "VPSS: input %ux%u rejected: must be >15 and even\n",
			width, height);
		return -1;
	}
	memset(arg, 0, sizeof arg);
	arg[0] = width;
	arg[1] = height;
	return vpss_ioctl(VPSS_SET_VI_ATTR, arg, "set_vi_attr");
}

int vpss_set_chn_attr(unsigned chn, uint32_t width, uint32_t height)
{
	uint32_t arg[3] = { chn, width, height };

	if (chn > VPSS_MAX_CHN) {
		fprintf(stderr, "VPSS: channel %u is outside 0..%u\n",
			chn, VPSS_MAX_CHN);
		return -1;
	}
	return vpss_ioctl(VPSS_SET_CHN_ATTR, arg, "set_chn_attr");
}

/* Enabling the pipeline. CAREFUL with the single argument word: it is NOT
 * the channel number.
 *
 * Analysis of vpu_enable (isp.ko 0xec38) and of its call from the handler (0xa20c):
 * the channel number arrives in r0 from the handler itself, and r1 = [sp+16] —
 * that is the word copied from the user, i.e. the second
 * argument. With r1 != 0 the function returns 0x80094007 having done nothing
 * (branch 0xecbc). That is exactly what I got by passing channel number 1 here.
 *
 * So the word is always zero. The channel number is left in the signature for
 * diagnostics and call compatibility. */
int vpss_enable(unsigned chn)
{
	uint32_t arg = 0;

	(void)chn;
	return vpss_ioctl(VPSS_ENABLE, &arg, "enable");
}

int vpss_open_chn(unsigned chn)
{
	uint32_t arg = chn;
	return vpss_ioctl(VPSS_OPEN_CHN, &arg, "open_chn");
}

int vpss_set_vo_mode(unsigned chn, uint32_t mode)
{
	uint32_t arg[2] = { chn, mode };
	return vpss_ioctl(VPSS_SET_VO_MODE, arg, "set_vo_mode");
}

/* Take the ready frame and return the buffer.
 *
 * Why this is needed at all. Until the frame is taken, its buffer is busy, and the hardware
 * has nowhere to write the next one: the input overflows (Vi Overflow), and on
 * overflow the driver resets the ISP (handle_isp_interrupt, the branch of bit 2 of status
 * word 0x0004 -> vpu_hook_reset). Hence the picture "processing
 * starts thousands of times and completes a dozen": the first frames get through,
 * after that the buffer is busy forever.
 *
 * The layout is taken from FH_VPSS_GetChnFrame_Ex (0x333e90): the buffer is 104 bytes,
 * the first word is the channel number, +0x58 the wait time in ms, +0x5c zero.
 * The hardware puts the reply into the same buffer; all we need from it is the index
 * (+0x08), which is passed back into UnlockChnFrameAdv.
 *
 * Stock calls GetChnFrame with a 1000 ms wait time (mov r2, #1000). */
int vpss_get_frame(unsigned chn, unsigned timeout_ms, struct vpss_frame *out)
{
	uint32_t arg[26] = {0};		/* 104 bytes */

	arg[0] = chn;
	arg[22] = timeout_ms;		/* +0x58 */
	arg[23] = 0;			/* +0x5c */

	if (vpss_ioctl(VPSS_GET_CHN_FRAME, arg, "get_chn_frame") != 0)
		return -1;

	/* The reply layout is taken from the decompilation of vpu_get_chn_frame (0xfa10),
	 * not guessed from the wrapper: the former fields gave garbage — "width"
	 * turned out to be the physical buffer address (0xa2dce000), and the "index"
	 * came out as 1440.
	 *
	 *   [0x18] buffer index   <- [channel+0x2cc], precisely what
	 *                            vpu_lock_buf_with_idx takes for locking
	 *   [3],[4] width,height  <- [channel+0x1e8], [+0x1ec]
	 *   [6],[7],[8]  plane 0: address and two addends (0x2ec,0x2f0,0x2f4)
	 *   [9],[10],[11] plane 1 (0x2fc, 0x300, 0x304)
	 *   [12],[13],[14] plane 2 (0x30c, 0x310, 0x314)
	 *   [5]  <- [channel+0x2e0]
	 *   [2]  NOT an index but the number of planes: 4 with format 5, otherwise 1
	 *   [0x12] format <- [channel+0x274] */
	if (out) {
		out->index = arg[0x18];
		out->width = arg[3];
		out->height = arg[4];
		out->paddr = arg[6];	/* Y */
		out->paddr_c = arg[9];	/* chroma — see the note below */
		out->planes = arg[2];
		out->format = arg[0x12];

		/* About the chroma plane, so as not to search all over again.
		 *
		 * Field [0x12] is NOT a pixel format code but vomode,
		 * the output mode. The driver takes it not from us but from its own
		 * channel table (.data of the isp module, +0x134, stride 13 words):
		 *     channel 0 -> vomode 1, allowed mask 0x2
		 *     channel 1 -> vomode 1, mask 0x2
		 *     channel 2 -> vomode 5, mask 0x20
		 * The mode of channel 0 cannot be changed: the mask allows only bit 1.
		 *
		 * Per vpu_set_chn_size_and_vomode (0x2167c), with vomode 0 or 1
		 * the layout must be NV12:
		 *     [channel+0x22c] = w * h        — Y size
		 *     [channel+0x230] = w * h / 2    — UV size
		 *
		 * HOWEVER, on the camera there is no chroma in the frame either at arg[9] or
		 * right after Y. Verified by measurements:
		 *   - at arg[9] (0xa3152000): exactly 128 in all bytes;
		 *   - at paddr + w*h (0xa2fcc000) and further: range 0..252,
		 *     means about 80, U and V do not differ (difference 0.06 on
		 *     one of the snapshots), and the picture reads as a regular
		 *     raster, not an image.
		 * That is, the area after Y is service data, not UV.
		 *
		 * Conclusion: the ISP currently does not produce chroma at all, and the reason
		 * is not where we read it from. The chroma pipeline registers
		 * (0x0a64..0x0a70, 0x0e00..0x0e0c) meanwhile match
		 * stock to the bit, so it has to be looked for elsewhere.
		 *
		 * Check of 24.12.2025, with the light in the room on
		 * (the former conclusion "the scene is gray, nothing to fix" is WRONG,
		 * the light was on, and there is still no chroma):
		 *
		 *  - in the 1920x1088 frame the luma is live (187..230, 42 gradations),
		 *    chroma is EXACTLY 128 in all 522240 samples, without a single
		 *    deviation;
		 *  - the chroma buffer at 0x1354 does NOT change between snapshots
		 *    on a live stream (same md5), the luma buffer at
		 *    0x1350 does change. The hardware writes Y and does not write UV;
		 *  - on stock the same buffer is filled (256 distinct values,
		 *    0..255) — stock does produce chroma;
		 *  - our UV address and stride are set correctly: 0x1354 = 0xa3152000,
		 *    0x1358 = 0x07800780 (1920 for both planes);
		 *  - vpu_calc_output_csize (0xd68c) returns w*h/2 with
		 *    vomode <= 1, that is, the output pipeline expects chroma;
		 *  - a full snapshot 0..0x3240 against live stock: 110
		 *    differences, of which in the color range 0x0a00..0x0e40
		 *    only two, and both are a buffer address and the IPF counter;
		 *  - the Bayer pattern (0x28, bits [1:2] and [3:4]) matches;
		 *  - the RGB->YUV matrix (0x0a64..0x0a70) and CCM (0x0a30..0x0a40)
		 *    are loaded with meaningful values, not zeros;
		 *  - writing the stock 0x03ff0080 to 0x0e08 (saturation) on a
		 *    live stream is accepted by the hardware but does not affect
		 *    chroma — the buffer stays the same;
		 *  - the gamma curves 0x1e00..0x1f40 (luma) and 0x1a44,
		 *    0x1b80, 0x1cc0 (color) are equally zero both on OURS
		 *    AND ON STOCK, that is, not used in this mode;
		 *  - block 0x0690..0x06b4 (gamma curve) is a FALSE LEAD,
		 *    checked and closed. At first it seemed that on stock it is
		 *    filled while ours is zero and writes are not accepted. In
		 *    fact it is a BANKED (shadow) register: on a live stream it
		 *    oscillates, and a read catches one value or the other. 20
		 *    quick reads in a row: ours 14 zeros and 6 correct,
		 *    stock 15 zeros and 5 correct — THE SAME. The former
		 *    "stock has it filled, ours is zero" resulted from the
		 *    snapshots being taken at different moments of the bank cycle.
		 *    Conclusion: the block is configured correctly and has nothing
		 *    to do with the missing chroma.
		 *
		 * Important about measurements: single reads of ISP registers
		 * must not be compared on a live stream — some are banked. Either
		 * read many times and compare the distribution, or
		 * take the snapshot on a stopped pipeline.
		 *
		 * The snapshot was retaken on a STOPPED pipeline — this way banked
		 * registers do not spoil the comparison. How to stop: clear
		 * bit 0 in 0x0100 (pkg ctrl, 0x05 -> 0x04), wait a couple of
		 * seconds. After that 12 reads in a row give the same, and
		 * between two snapshots only 2 registers float (0x0030 and
		 * 0x1420) versus hundreds on a live pipeline. Important: the tables
		 * must be ALREADY applied, that is, first start the pipeline
		 * in the usual way and only then stop it; with --no-start
		 * the settings are not written and there is nothing to compare.
		 *
		 * Result of the stable comparison (both on a stopped pipeline,
		 * two snapshots on each side to filter out what is measured):
		 * 70 stable differences, and ALL of them are outside the chroma pipeline —
		 * these are geometry (ours 1920x1088, stock 2560x1440), the scaler
		 * coefficients 0x1230..0x124c, blocks 0x0f2c..0x0fa0 and
		 * 0x1258..0x12e8, and the unused channels 1 and 2.
		 *
		 * In the range 0x0a00..0x0e40 there are exactly two differences: 0x0aa4
		 * (buffer address) and 0x0c94 (IPF statistics counter). All
		 * chroma pipeline registers match stock bit for bit:
		 * RGB->YUV matrix 0x0a64..0x0a70, CCM 0x0a30, saturation
		 * 0x0e00..0x0e0c, white balance 0x0570/0x0574, Bayer
		 * pattern 0x0028.
		 *
		 * So the reason for the missing chroma is NOT in the value of some
		 * ISP register: by registers we are identical to stock. It has to
		 * be looked for in what we do not do at all — in the sequence
		 * of commands to the driver (ioctl), not in the hardware setup.
		 *
		 * The ioctl sequence HAS BEEN CHECKED (tracing with VPSS_TRACE=1
		 * against the stock analysis). Our initialization order:
		 *   query_sys_mem, sys_init_mem, query_use_cache,
		 *   (query_chn_mem, chn_init_mem) x3, set_vi_attr, enable,
		 *   set_ldc_cfg, set_chn_attr, open_chn, set_vo_mode,
		 *   set_frm_ctrl, get_frm_ctrl, get_vi_attr, open_ycmean,
		 *   get_vi_attr, then (get_chn_frame, unlock_frame) in a loop.
		 *
		 * Stock has 42 commands, we have 17. Of the 27 missing, it was checked
		 * which ones stock ACTUALLY CALLS (rather than merely has in its API):
		 *   - FH_VPSS_SetYCmeanMode  — does NOT call it once (0 calls),
		 *   - FH_VPSS_SetRGBPreAttr  — does NOT call,
		 *   - FH_VPSS_SetDefaultScalerSize — does NOT call,
		 *   - FH_VPSS_SetScalerCoeff — only via SET_API, that is,
		 *     from the handler table, not from the setup path,
		 *   - FH_VPSS_GetYCmean      — calls (4 times): stock reads the chroma
		 *     statistics, but that is a READ, not configuration.
		 * The rest are graphs (GraphV2), frame buffers, rotation and
		 * getters; they have nothing to do with producing chroma.
		 *
		 * Verified on the camera: ycmean_4 via /proc/driver/vpu
		 * (mode 4, as vpu_set_ycmean_mode requires) does not affect the frame's
		 * chroma — U and V are still exactly 128. This
		 * confirms that ycmean is a block of brightness and chroma
		 * STATISTICS, not a source of UV in the frame.
		 *
		 * Also found out about the channel format: the driver itself names the
		 * capabilities in reply to vofmt_0_0_0 —
		 *   «Invalid format capability![User-0x0 vs IP-0x2 --> 0x0]»
		 * That is, channel 0 has capability mask 0x2, the only
		 * allowed default format is 1, and vofmt_0_2_1
		 * is accepted while vofmt_0_2_0 is rejected. Our format 1 is the
		 * only possible one, there is nothing to replace it with.
		 *
		 * Also: colorbar_[fps] of isp.ko (the internal bar generator,
		 * set BEFORE initialization) does not get along with our setup:
		 * with colorbar_25 there is an overflow on every frame (424 overflows,
		 * 425 resets), frames do not reach the channel at all. It is no good
		 * as a way to test the output pipeline bypassing the sensor.
		 *
		 * THE OUTPUT PIPELINE IS FULLY ANALYZED (isp.ko):
		 *   vpu_set_chn_addr (0x145e4) — addresses, block 0x1340:
		 *     channel 0: +0x10 = 0x1350 (Y), +0x14 = 0x1354 (UV)
		 *     channel 1: +0x1c = 0x135c (Y), +0x20 = 0x1360 (UV)
		 *     channel 2: +0x28 = 0x1368 — ONE address, no chroma
		 *   vpu_set_chn_stride (0x144b0) — stride, 0x1358/0x1364/0x136c
		 *   vpu_chn_enable (0x13d20) — enable in 0x0030:
		 *     bit 20 channel 0, bit 21 channel 1, bit 22 channel 2
		 *   vpu_set_chn_mode (0x14544) — mode: 0x0030 bit 9 and
		 *     0x00e8 bit 24 for channel 0
		 *   vpu_set_scale (0x143ec) — channel 0 scale in 0xf14
		 *     (luma), 0xf18 and 0xf1c (two chroma ones, the same
		 *     value is written to both)
		 *   vpu_calc_cdata_offset (0xd72c) — with vomode 0 or 1
		 *     chroma offset = (w*h + 1023) & ~1023, computed
		 *     from [channel+0x1e0]/[+0x1e4], that is, from the channel
		 *     CAPACITY, not from the frame size: both ours and stock have UV = Y +
		 *     0x384000 (2560*1440), which agrees.
		 * EVERYTHING listed matches stock on our side: bits 20/21/22
		 * and 9 in 0x0030 are set, 0x00e8 bit 24 is zero on both,
		 * scale 0xf14..0xf1c is zero on both (1:1), UV address and stride
		 * are set. That is, the output pipeline is configured correctly.
		 *
		 * AN IMPORTANT CORRECTION to the conclusion "stock does produce chroma".
		 * It was made from the contents of the stock buffer at 0xa0384000 and is
		 * WRONG. On live stock (counters grow, 2183 -> 2259 in
		 * 3 s) the buffers at 0x1350 and 0x1354 DO NOT CHANGE at all: md5 is the
		 * same after 4 seconds, after several hours, and after a
		 * reboot. Moreover, this applies to LUMA too: 0xa0000000
		 * is also static and contains no picture (mean 54.6, 55%
		 * zeros). So stock writes frames elsewhere, and its registers
		 * 0x1350/0x1354 hold some other buffer.
		 * Consequently the comparison "stock has chroma filled, we have
		 * 128" compared our live memory with someone else's static one, and
		 * no conclusion about whether stock produces chroma follows from
		 * it. This question is OPEN again. */
	}
	return (int)arg[0x18];
}

int vpss_release_frame(unsigned chn, uint32_t index)
{
	uint32_t arg[2] = { chn, index };
	return vpss_ioctl(VPSS_UNLOCK_FRAME, arg, "unlock_frame");
}

/* Reply: {w, h, phys, virt, size, bytes per line, pts}. The driver does not read the channel number: always zero. */
int vpss_get_bgm(struct vpss_luma *out)
{
	uint32_t a[8] = { 0 };

	if (vpss_ioctl(VPSS_GET_BGM_DATA, a, "get_bgm_data") != 0)
		return -1;
	out->w = a[0];
	out->h = a[1];
	out->paddr = a[2];
	out->stride = a[5];
	out->pts = a[6] | (uint64_t)a[7] << 32;
	return 0;
}

/* Read the input attributes and AT THE SAME TIME unfreeze the video.
 *
 * Unfreezing here is not a trick but the very reason the command is called: stock
 * calls it regularly, and only it clears [group+0x318]. The attribute
 * values are returned if out is not NULL (three words: width, height,
 * the third is not analyzed). */
int vpss_get_vi_attr(uint32_t out[3])
{
	uint32_t arg[3] = { 0, 0, 0 };
	int rc = vpss_ioctl(VPSS_GET_VI_ATTR, arg, "get_vi_attr");

	if (rc == 0 && out) {
		out[0] = arg[0];
		out[1] = arg[1];
		out[2] = arg[2];
	}
	return rc;
}

/* Read the frame control setting (nr=164).
 * Stock calls it right after opening each channel. What exactly is read
 * is not analyzed; the fact of the access itself matters — we repeat the stock order. */
int vpss_get_frm_ctrl(uint32_t out[2])
{
	uint32_t arg[2] = { 0, 0 };
	int rc = vpss_ioctl(VPSS_GET_FRM_CTRL, arg, "get_frm_ctrl");

	if (rc == 0 && out) {
		out[0] = arg[0];
		out[1] = arg[1];
	}
	return rc;
}

/* Open the mean brightness count (nr=165). Without it vpu_get_ycmean_frame
 * refuses: it requires [group+0x248] == 1. */
int vpss_open_ycmean(void)
{
	uint32_t arg = 0;
	return vpss_ioctl(VPSS_OPEN_YCMEAN, &arg, "open_ycmean");
}

void vpss_close_ycmean(void)
{
	uint32_t arg = 0;
	ioctl(vpss_fd, VPSS_CLOSE_YCMEAN, &arg);
}

/* Take a mean brightness frame (nr=128). The driver returns 28 bytes:
 * three words from [group+0x274], three from [group+0x284], then [group+0x294];
 * words 2 and 5 the driver recalculates itself from the geometry (vpu_get_ycmean_frame
 * 0xfd88..0xfdd0). Requires no input data, only outputs.
 *
 * Stock calls it regularly during streaming (65 times in 30 s). */
int vpss_get_ycmean(uint32_t out[7])
{
	uint32_t arg[7];
	int rc;

	memset(arg, 0, sizeof arg);
	rc = vpss_ioctl(VPSS_GET_YCMEAN, arg, "get_ycmean");
	if (rc == 0 && out)
		memcpy(out, arg, sizeof arg);
	return rc;
}

/* Distortion correction (nr=185): turn off, but with real geometry.
 * The driver rejects zero width even with correction off, so
 * we pass the frame size — otherwise the command simply does not get through. */
int vpss_set_ldc_off(unsigned w, unsigned h)
{
	uint32_t arg[4] = { 0, w, h, 0 };
	return vpss_ioctl(VPSS_SET_LDC_CFG, arg, "set_ldc_cfg");
}

/* Channel frame rate limit (nr=120): num frames per den seconds.
 * Both half-words are put into one word; zeros are not allowed, see the layout
 * analysis at VPSS_SET_FRM_CTRL. */
int vpss_set_frm_ctrl(unsigned chn, unsigned num, unsigned den)
{
	uint32_t arg[2] = { chn, (den << 16) | (num & 0xffff) };
	return vpss_ioctl(VPSS_SET_FRM_CTRL, arg, "set_frm_ctrl");
}

/*
 * Channel graphics layer: nr=175, 72 B — stock FH_VPSS_SetChnGraphV2
 * (0x335680), in the driver vpu_set_chn_gosd -> vpu_set_gosd -> vpu_set_logo_reg
 * (analysis — doc/disasm/c/gosd_isp_ko.c, the stock side — osd_stock.c).
 *
 * TRAP: FH_VPSS_SetOsd / SetOsdAddr / OpenOsdtext, which the names
 * pointed to, are dummies both in our libdsp and on stock (they return 0xa0094007,
 * "not supported"). There is one working path — this one.
 *
 * Layout (18 words). The driver names the fields itself in the refusals of
 * vpu_set_gosd; stock has the same structure, only without the first word and with
 * enable and idx swapped:
 *   [0] chan_idx    [1] logo_idx 0..3   [2] enable
 *   [3] bits per pixel: 1, 2, 4, 8 — palette indices, 16, 32 — direct color
 *   [4] physical address of the picture — goes into the register as is
 *   [5] transparent color enabled [6] transparent color (16 bit)
 *   [7] global alpha enabled      [8] global alpha (8 bit)
 *   [9] RGB16 type (3 bits); stock always writes 2
 *   [10] extmode  [11] dtvmode  [12] rgbmode — one bit each
 *   [13] width    [14] height   [15] x  [16] y
 *   [17] line stride in bytes; stock: ((width * bits + 63) >> 3) & ~7
 * The driver checks that the layer is entirely inside the channel frame and that the channel
 * is open (otherwise 0x80094008). Before writing the registers it waits for the end of a frame
 * (vpu_wait_unuse), so the call takes up to one frame.
 *
 * The palette is a separate command (nr=179, 524 B); at 16 bits per pixel it is not
 * involved: vpss_set_gosd_palette.
 */
#define VPSS_SET_CHN_GOSD   0xc04869afu
#define GOSD_RGB16_TYPE     2u

#define VPSS_SET_GOSD_COLOR 0xc20c69b3u

uint32_t vpss_gosd_stride(uint32_t width, uint32_t bpp)
{
	return (width * bpp + 63u) >> 3 & ~7u;
}

int vpss_set_chn_gosd(unsigned chn, unsigned idx, const struct vpss_gosd *g)
{
	uint32_t arg[18] = { 0 }, bpp = g->bpp ? g->bpp : 16;

	arg[0] = chn;
	arg[1] = idx;
	arg[2] = g->enable;
	arg[3] = bpp;
	arg[4] = g->paddr;
	arg[9] = GOSD_RGB16_TYPE;
	arg[13] = g->width;
	arg[14] = g->height;
	arg[15] = g->x;
	arg[16] = g->y;
	arg[17] = vpss_gosd_stride(g->width, bpp);
	return vpss_ioctl(VPSS_SET_CHN_GOSD, arg, "set_chn_gosd");
}

/* [0] channel, [1] layer, [2] palette half, [3..130] 128 colors. Stock sends
 * both halves, but the driver takes 16 words from the first and does not write the second
 * at all (vpu_set_gosd_color) — we send one. */
int vpss_set_gosd_palette(unsigned chn, unsigned idx, const uint32_t *argb, unsigned n)
{
	uint32_t arg[131] = { chn, idx, 0 };

	memcpy(arg + 3, argb, (n > 16 ? 16 : n) * sizeof *argb);
	return vpss_ioctl(VPSS_SET_GOSD_COLOR, arg, "set_gosd_color");
}

void vpss_chn_down(unsigned chn)
{
	uint32_t arg = chn;

	ioctl(vpss_fd, VPSS_CLOSE_CHN, &arg);
	ioctl(vpss_fd, VPSS_DISABLE, &arg);
}
