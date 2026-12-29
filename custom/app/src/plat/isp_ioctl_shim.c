/*
 * isp_ioctl_shim.c — fixes the ioctl sizes with which libispcore.so calls isp.ko.
 *
 * WHY. The MPP libraries from the OpenIPC package fullhan-osdrv-fh8852v200 were built in 2021,
 * while the kernel modules in our camera are from 2022 (V1.1.1 against V1.1.0.P12 in the library itself).
 * Over that year some ISP structures changed size, and the size is part of the ioctl command
 * NUMBER (bits 16..29 in the _IOC encoding). As a result the command number does not match, and the driver
 * answers 0x80094087 — "I don't know this command". Because of one such mismatch
 * API_ISP_Init does not come up at all.
 *
 * Exactly the same ailment was already met with the encoder: there the library sent GET_SYS_SIZE
 * with four bytes instead of eight, and it looked like an "MPP version incompatibility"
 * until the number was checked (see doc/fullhan-api.md).
 *
 * HOW. The command number carries both size and direction, but the driver compares it as a whole,
 * so it is enough to substitute the size with the one the driver expects: the structure itself in
 * memory does not change — only the number in the command number changes. This is safe because
 * the driver expects a structure of GREATER or equal size everywhere it reads from
 * user memory (8 against 12 in GET_CHIP_INFO is an exception, there the driver
 * reads less than the library gave; there is all the more room in the library's buffer).
 * So as not to rely on this reasoning, in doubtful cases we widen the buffer
 * ourselves — see the table below.
 *
 * WHY THIS WORKS. The libraries call ioctl() through the PLT, i.e. through a jump
 * table filled by the dynamic loader. The ioctl symbol from the main
 * binary takes precedence over libc, so our function intercepts the calls of all
 * libraries without touching a single byte of them. No LD_PRELOAD and no .so patches.
 *
 * WHAT EXACTLY WE SUBSTITUTE. The list was obtained by comparing the command table in isp.ko (95 of them) with
 * the numbers libispcore.so sends, and was CHECKED on a live driver: for each pair
 * the library variant returns 0x80094087, the driver variant 0. The check is done by the
 * viprobe probe, its output is in doc/fullhan-api.md.
 *
 * THE SECOND PART: VPSS. There it is not the size that differs but the addressing itself, and that is a separate
 * rule, not a few more rows in the table:
 *
 *   library: type 'V' (0x56), device /dev/media_process
 *   driver:  type 'i' (0x69), device /dev/isp, and nr GREATER BY 100
 *
 * Checked by matching all VPSS commands from libdsp against the isp.ko command table:
 * the rule "type 'V' -> 'i', nr += 100" holds for 57 out of 62. The remaining five the driver
 * does not know with any size (see vpss_gone[] below) — and this is not a gap in the analysis:
 * their nr falls out of the continuous runs the driver supports (there are 114 and 116,
 * no 115; there are 120 and 122, no 121; there are 175 and 177, no 176).
 *
 * Function names in kernel oopses confirmed the addressee independently: accessing these
 * commands crashes `vpu_open_chn` and `vpu_set_chn_attr` **from the isp module** — i.e.
 * the VPSS handlers really live there and not in media_process.
 *
 * About the device. The assumption "fh_sys_open_device will open /dev/isp, and fixing the number is enough"
 * did NOT PASS the check. After FH_SYS_Init only media_process, enc, jpeg and bgm are open:
 * /dev/isp is not opened at all (the board has no /dev/vpu, and Init_Pre takes the
 * FH_VPSS_SysInitMem branch, skipping the ISP open). The library sends VPSS commands to fd 0 — its own
 * uninitialised variable, i.e. to stdin; hence rc=-1 without an MPP code, and complete
 * silence in dmesg: nothing reaches the kernel.
 *
 * So the shim opens /dev/isp itself and substitutes NOT only the command number but the descriptor too.
 * It opens lazily, at the first VPSS command, and keeps it open until the process ends.
 *
 * If the driver turns out to be of a different build, the table becomes wrong — so the shim
 * does not stay silent: it reports each substitution once (ISP_SHIM_VERBOSE=1 — every one).
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <dlfcn.h>

/* _IOC encoding: bits 0..7 nr, 8..15 type, 16..29 size, 30..31 direction. */
#define IOC_NR(c)    ( (c)        & 0xff)
#define IOC_TYPE(c)  (((c) >>  8) & 0xff)
#define IOC_SIZE(c)  (((c) >> 16) & 0x3fff)
#define IOC_DIR(c)   (((c) >> 30) & 0x3)
#define IOC_MAKE(dir, type, nr, size) \
    ((unsigned long)(((dir) << 30) | ((type) << 8) | (nr) | ((size) << 16)))

/*
 * Table: what the library sends -> what the driver expects.
 *
 * type is 'i' (0x69) for all — these are ISP commands. The "needed" size is taken from the analysis of isp.ko
 * (movw/movt pairs in isp_ioctl) and confirmed by a call on the camera.
 *
 * need_bytes — how many bytes the driver may touch. Where it is more than the library gives,
 * the call goes through our widened buffer: otherwise the driver would write past the edge of someone else's
 * structure. This is the main reason the shim is not limited to fixing the number.
 */
static const struct {
    unsigned long from;      /* number the library sends */
    unsigned long to;        /* number the driver accepts */
    unsigned      need_bytes;/* how many bytes the driver needs */
    const char   *what;      /* for the message */
} fixups[] = {
    { 0x800c6929ul, 0x80086929ul,  8, "GET_CHIP_INFO"        },
    { 0x8010690eul, 0x8014690eul, 20, "VI_STAT/MIRROR"       },
    { 0x802c6926ul, 0x80306926ul, 48, "BUFFER_SIZE_CALC"     },
    /* These two substitutions are WRONG and are disabled. 0x40486940 is a request for a 72-byte
     * structure with buffer addresses, while the driver's 0x40046940 with the same nr is
     * a completely different command: a blocking wait for an interrupt that
     * (init_wait_entry/prepare_to_wait_event/schedule_timeout/finish_wait),
     * takes a 4-byte timeout. The substitution sent isp_core_get_buffer_address
     * into an eternal wait. In an ordinary run neither command is called at all
     * (checked by tracing), so no harm has been done so far.
     * { 0x40486940ul, 0x40046940ul,  4, "CHECK_CORE_STATUS"    },
     * { 0x4048693ful, 0x4004693ful,  4, "BUFFER_ADDRESS"       },
     */
    { 0x40046936ul, 0xc0086936ul,  8, "CORE_RUN"             },
    { 0x00006941ul, 0x40026941ul,  2, "CLEAR_USER_BUF_INFO"  },
};
#define NFIXUPS (sizeof fixups / sizeof fixups[0])

/*
 * VPSS commands that our driver does not have with any size. Listed by nr
 * AFTER recalculation (i.e. as the driver would expect them), so that the comparison is direct.
 *
 * For these the shim substitutes nothing: let the call go as is and honestly fail.
 * Slipping a "similar" command in here would be worse than a silent refusal — the driver would execute
 * something other than what was asked. Instead the shim says once which function was left without an addressee:
 * if any of them turns out to be needed for the first frame, we will learn it from the log
 * and not from puzzling behaviour.
 *
 * Important about OpenChn: it is on this list, and that is no small thing. A channel apparently has to be opened
 * some other way — either another command does it, or the channel opens as a side effect.
 * To be found out on a live camera, not guessed.
 */
static const struct {
    unsigned nr;             /* nr as the driver would expect it (already +100) */
    const char *what;
} vpss_gone[] = {
    { 115, "OpenChn"       },
    { 121, "GetFramectrl"  },
    { 176, "GetChnGraphV2" },
    { 187, "SetChnApcAttr" },
    { 188, "GetChnApcAttr" },
};
#define NGONE (sizeof vpss_gone / sizeof vpss_gone[0])

/* How far the VPSS command numbers are shifted between library and driver. */
#define VPSS_NR_SHIFT  100

static int verbose = -1;      /* -1 — environment not read yet */
static unsigned char reported[NFIXUPS];
static unsigned char gone_reported[NGONE];
static unsigned char vpss_reported;

/* The signature must match the declaration in musl: there it is int ioctl(int, int, ...).
 * The type of the second argument is int, not unsigned long, otherwise the compiler rightly
 * complains about conflicting declarations. Command numbers with the top bit set
 * (direction _IOR) then arrive negative — so inside we immediately
 * convert them to unsigned without touching the bits themselves. */
static int (*real_ioctl)(int, int, ...);

static void shim_init(void)
{
    if (verbose < 0) {
        const char *v = getenv("ISP_SHIM_VERBOSE");
        verbose = (v && *v == '1') ? 1 : 0;
    }
    if (!real_ioctl) {
        /* The real ioctl from libc. dlsym(RTLD_NEXT) is the usual way to call what
         * we have shadowed; musl has it and it works for libc functions. */
        real_ioctl = (int (*)(int, int, ...))dlsym(RTLD_NEXT, "ioctl");
        if (!real_ioctl) {
            fprintf(stderr, "isp_shim: real ioctl not found: %s\n", dlerror());
            abort();          /* nothing works without it anyway */
        }
    }
}

/* Which device is behind the descriptor. Needed to check the guess "VPSS commands already
 * go to /dev/isp": the shim fixes the command number, but the device is chosen by the caller,
 * and if libdsp sends them to /dev/media_process, fixing the number is useless. */
/* Our own /dev/isp descriptor for VPSS commands: libdsp does not open it (see the header).
 * Lazily, once; on failure return -1 and pass the command through as is. */
static int isp_fd = -1;

static int vpss_dev(void)
{
    if (isp_fd < 0) {
        isp_fd = open("/dev/isp", O_RDWR);
        if (isp_fd < 0)
            fprintf(stderr, "isp_shim: cannot open /dev/isp: %s\n", strerror(errno));
        else
            fprintf(stderr, "isp_shim: opened /dev/isp itself (fd %d): libdsp does not\n",
                    isp_fd);
    }
    return isp_fd;
}

static const char *fd_dev(int fd)
{
    static char buf[64];
    char link[32];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    const ssize_t n = readlink(link, buf, sizeof buf - 1);
    if (n <= 0)
        return "?";
    buf[n] = 0;
    return buf;
}

/* --------------------------------------------- video memory allocation (vmm mmb_alloc)
 * The same ailment as with the register address: the size arrives with garbage in the upper half-word
 * (see the header and doc/fullhan-api.md). The driver prints the request in plain text, for example
 * mmb_alloc(isp, 1053607168, 0x00010000, 0, ) — that is 1005 MiB with a 26 MiB pool, while
 * the lower 16 bits (0xc500 = 49 KiB) are plausible.
 *
 * We don't guess the layout of the 80-byte structure: we look in it for a word whose upper
 * half-word is non-zero and whose value does not fit into the pool, and fix only that. Fields with zone
 * names ('isp', '') are not touched: strings don't meet this condition, because
 * we search not by offset but by magnitude.
 */
#define VMM_IOC_ALLOC   0xc0506d0aul    /* type 'm', nr=10, 80 b — caught on hardware */
#define VMM_IOC_REMAP   0xc0506d14ul    /* type 'm', nr=20, 80 b — this is the one that fails with ENOMEM */
#define VMM_POOL_BYTES  (26u * 1024u * 1024u)

static int vmm_fix_reported;

/* Targeted fix of the length in a vmm request. The layout of the 80-byte structure was taken from a live
 * request (ISP_SHIM_DUMP_VMM), not guessed:
 *
 *   [0] a2580000  physical address (start of our mmz pool)
 *   [2] 00010000  alignment, 64 KiB
 *   [3] 7d35f100  LENGTH — the lower half-word is correct, the upper is garbage
 *   [7] 00707369  "isp" — zone name
 *
 * We fix only word [3] and only when the upper half-word makes the length definitely
 * impossible (larger than the pool). Correct values are left alone: if one day the library starts
 * sending a normal length, the fix switches itself off.
 */
#define VMM_LEN_WORD    3

static int vmm_len_reported;

static void vmm_fix_len(void *arg)
{
    if (!arg)
        return;

    uint32_t *const w = (uint32_t *)arg;
    const uint32_t v = w[VMM_LEN_WORD];

    if (v <= VMM_POOL_BYTES)
        return;                     /* length within the pool — none of our business */

    const uint32_t low = v & 0xffffu;
    if (low == 0 || low > VMM_POOL_BYTES)
        return;                     /* the lower half-word does not look like a length */

    if (!vmm_len_reported) {
        fprintf(stderr, "isp_shim: vmm length 0x%08x -> 0x%04x (%u bytes): "
                "the high half-word is garbage\n",
                (unsigned)v, (unsigned)low, (unsigned)low);
        vmm_len_reported = 1;
    }
    w[VMM_LEN_WORD] = low;
}

/* Printing the 80-byte vmm structure: needed to find the length field for certain, not by
 * guessing from magnitude (the "by magnitude" fix has already hit the wrong field — see vmm_fix_size). */
static void vmm_dump(const char *tag, const void *arg)
{
    const uint32_t *w = (const uint32_t *)arg;
    fprintf(stderr, "isp_shim: %s, 80 bytes as words:\n", tag);
    for (unsigned i = 0; i < 80 / sizeof *w; i += 4)
        fprintf(stderr, "   [%2u] %08x %08x %08x %08x\n",
                i, w[i], w[i + 1], w[i + 2], w[i + 3]);
}

/* Fix the size in place; return 1 if something was corrected. */
static int vmm_fix_size(void *arg)
{
    if (!arg)
        return 0;

    uint32_t *w = (uint32_t *)arg;
    int fixed = 0;

    for (unsigned i = 0; i < 80 / sizeof *w; i++) {
        const uint32_t v = w[i];

        /* Candidate: larger than the pool, but the lower half-word is reasonable (non-zero). */
        if (v <= VMM_POOL_BYTES || (v & 0xffff) == 0)
            continue;

        const uint32_t low = v & 0xffffu;
        if (low > VMM_POOL_BYTES)
            continue;

        if (!vmm_fix_reported) {
            fprintf(stderr, "isp_shim: vmm alloc: size %u (0x%08x) -> %u (0x%04x), "
                    "word %u: the high half-word is garbage\n",
                    (unsigned)v, (unsigned)v, (unsigned)low, (unsigned)low, i);
            vmm_fix_reported = 1;
        }
        w[i] = low;
        fixed = 1;
    }
    return fixed;
}

/* --------------------------------------------------- ISP register addresses
 * Why this is here. isp_core_init has to learn the physical register addresses with
 * ioctl command 0x0000690a (nr=10), but the driver does not know it (the table has nr=9 and nr=15, the tenth
 * is missing). The structure stays unfilled, and garbage goes into mmap: 0x438 = 1080,
 * the frame height instead of an address. The addresses themselves are hardcoded in libispcore as constants and on the hardware
 * map without complaint — checked with the memtest probe.
 *
 * So the shim substitutes the address itself. We recognise the call by the length: in the code it is set
 * by a constant (mov r2, #8960 and mov r2, #40960) and arrives undistorted — only the
 * address is wrong. We substitute only for an unaligned offset: a correct one is left alone, so that the fix
 * switches itself off if one day the library starts sending the right value.
 */
static const struct {
    size_t        len;      /* mapping length: we recognise the call by it */
    unsigned long phys;     /* physical register address (constant from libispcore) */
    const char   *what;
} isp_reg_map[] = {
    {  8960, 0xe8400000ul, "ispp_reg"  },
    { 40960, 0xe8500000ul, "isp_reg"   },
};
#define NREGMAP (sizeof isp_reg_map / sizeof isp_reg_map[0])

static int regmap_reported[NREGMAP];

/* --------------------------------------------------------------- mmap: diagnostics
 * isp_core_init fails at isp_mmap (error 0xa008400b: source 0xa0 — the library, i.e.
 * it did not reach the kernel). isp_mmap calls mmap directly and gets the descriptor from outside — exactly
 * the same scheme VPSS got burnt on. We intercept it to see which fd it is.
 * For now we only print: substituting blindly is not allowed, facts first. */
static void *(*real_mmap)(void *, size_t, int, int, int, off_t);

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    if (!real_mmap)
        real_mmap = (void *(*)(void *, size_t, int, int, int, off_t))dlsym(RTLD_NEXT, "mmap");

    /* Register address substitution: only on /dev/mem, only for an unaligned offset
     * and only for the lengths libispcore sets with constants. */
    if (fd >= 0 && (off & 0xfff) && strcmp(fd_dev(fd), "/dev/mem") == 0 &&
        getenv("ISP_SHIM_NO_REGMAP") == NULL) {
        for (unsigned i = 0; i < NREGMAP; i++) {
            if (isp_reg_map[i].len != len)
                continue;
            if (!regmap_reported[i]) {
                fprintf(stderr, "isp_shim: %s: address 0x%lx -> 0x%lx "
                        "(the driver does not know ioctl nr=10, no address received)\n",
                        isp_reg_map[i].what, (unsigned long)off, isp_reg_map[i].phys);
                regmap_reported[i] = 1;
            }
            off = (off_t)isp_reg_map[i].phys;
            break;
        }
    }

    void *const rc = real_mmap(addr, len, prot, flags, fd, off);

    /* Unaligned offset on /dev/mem: the kernel must answer EINVAL (mmap requires
     * a multiple of the page). That is what the library does — in isp_core_init the physical address
     * of the registers is taken from the structure, and there it turns out to be 0x438 = 1080, i.e. the frame
     * height instead of an address. The addresses themselves are hardcoded in libispcore as constants (0xe8400000 and
     * 0xe8500000) and on the hardware map without question — checked with the memtest probe.
     * So there is nothing to substitute blindly here: first we show what exactly arrived. */
    /* Diagnostics: the mmap argument order in ARM EABI — the fifth (fd) and sixth (off) go
     * through the stack, so a mix-up is most likely in exactly those. Print everything. */
    if (fd >= 0 && getenv("ISP_SHIM_MMAP") != NULL)
        fprintf(stderr, "isp_shim: mmap(addr=%p, len=%zu, prot=0x%x, flags=0x%x, "
                "fd=%d = %s, off=0x%lx)\n",
                addr, len, (unsigned)prot, (unsigned)flags, fd, fd_dev(fd),
                (unsigned long)off);

    if (fd >= 0 && rc == MAP_FAILED && (off & 0xfff))
        fprintf(stderr, "isp_shim: WARNING mmap off=0x%lx is not a multiple of 4096 "
                "(0x%lx = %lu, looks like a frame size, not an address)\n",
                (unsigned long)off, (unsigned long)off, (unsigned long)off);

    /* Mappings of our own memory (fd < 0) are of no interest — only devices. */
    if (fd >= 0)
        fprintf(stderr, "isp_shim: mmap(len=%zu, fd=%d = %s, off=0x%lx) = %s\n",
                len, fd, fd_dev(fd), (unsigned long)off,
                rc == MAP_FAILED ? strerror(errno) : "ok");
    return rc;
}

int ioctl(int fd, int request_signed, ...)
{
    va_list ap;
    va_start(ap, request_signed);
    void *arg = va_arg(ap, void *);
    va_end(ap);

    /* The command number is a set of bits, not a number: convert without changing the representation. */
    const unsigned long request = (unsigned long)(unsigned int)request_signed;

    shim_init();

    /*
     * VPSS: type 'V' -> 'i', nr += 100. The rule is general, so there is no 57-row table.
     * Size and direction are preserved: only the addressing differs.
     */
    if (IOC_TYPE(request) == 'V') {
        const unsigned nr = (unsigned)IOC_NR(request) + VPSS_NR_SHIFT;

        for (unsigned i = 0; i < NGONE; i++) {
            if (vpss_gone[i].nr != nr)
                continue;
            /* The driver has no such command — pass it through as is, let it fail honestly. */
            if (!gone_reported[i]) {
                fprintf(stderr, "isp_shim: FH_VPSS_%s (nr %u -> %u) is unknown to the driver, "
                        "passing through as is\n",
                        vpss_gone[i].what, (unsigned)IOC_NR(request), nr);
                gone_reported[i] = 1;
            }
            return real_ioctl(fd, request_signed, arg);
        }

        if (nr > 0xff) {           /* it will not go past the nr byte, but let's check */
            fprintf(stderr, "isp_shim: VPSS nr=%u does not fit in a byte, passing through\n", nr);
            return real_ioctl(fd, request_signed, arg);
        }

        const unsigned long to = IOC_MAKE(IOC_DIR(request), 'i', nr, IOC_SIZE(request));

        if (verbose || !vpss_reported) {
            fprintf(stderr, "isp_shim: VPSS 'V' -> 'i', nr += %d "
                    "(first: 0x%08lx -> 0x%08lx, fd %d = %s)%s\n",
                    VPSS_NR_SHIFT, request, to, fd, fd_dev(fd),
                    verbose ? "" : " [silent from now on]");
            vpss_reported = 1;
        } else if (verbose) {
            fprintf(stderr, "isp_shim: VPSS 0x%08lx -> 0x%08lx\n", request, to);
        }

        /* The device is substituted too: libdsp sends these commands to fd 0 (see the header). */
        const int dev = vpss_dev();
        return real_ioctl(dev >= 0 ? dev : fd, (int)to, arg);
    }

    /* The size fix is off: a fix by magnitude hits the wrong field. Details are
     * in doc/fullhan-api.md — isp_malloc prints 0xfe0f8100 as the "free size", so
     * it is an internal counter of the library, not an allocation argument. Left for
     * history; enable only together with exact knowledge of the 80-byte structure layout. */
    if (request == VMM_IOC_ALLOC && getenv("ISP_SHIM_FIX_VMM") != NULL)
        vmm_fix_size(arg);

    /* First look at what is in the structure: the length with garbage is visible in dmesg
     * (do_mmap_pgoff ... 4043079680), we will find its word and fix it precisely. */
    if (request == VMM_IOC_REMAP && getenv("ISP_SHIM_DUMP_VMM") != NULL)
        vmm_dump("vmm remap before sending", arg);

    /* Length fix: both for alloc and for remap — they share the structure. */
    if (request == VMM_IOC_REMAP || request == VMM_IOC_ALLOC)
        vmm_fix_len(arg);

    /* Three commands fill the module size table (Buffer_ModuleBufferSizeCacluate):
     * nr=33, nr=38 (whose size we fix) and nr=58. If any of them returns an error, the table
     * stays with garbage, and Buffer_TotalSizeCacluate computes the impossible. We look at the
     * results: ISP_SHIM_TRACE_TBL=1. */
    if (getenv("ISP_SHIM_TRACE_TBL") != NULL && IOC_TYPE(request) == 'i') {
        const unsigned nr = (unsigned)IOC_NR(request);
        if (nr == 33 || nr == 38 || nr == 58) {
            const unsigned long to = (nr == 38) ? 0x80306926ul : request;
            const int rc = real_ioctl(fd, (int)to, arg);
            fprintf(stderr, "isp_tbl: nr=%u (0x%08lx) = %d%s\n",
                    nr, to, rc, rc ? "  <-- ERROR" : "");
            /* What the driver put into the buffer: the required size is computed from these numbers. */
            if (arg && IOC_SIZE(to) >= 4) {
                const uint32_t *w = (const uint32_t *)arg;
                const unsigned n = IOC_SIZE(to) / 4;
                fprintf(stderr, "         data (%u words):", n);
                for (unsigned k = 0; k < n && k < 12; k++)
                    fprintf(stderr, " %08x", w[k]);
                fprintf(stderr, "\n");
            }
            return rc;
        }
    }

    /* Diagnostics of other commands: we need to catch the number of the memory allocation in vmm (mmb_alloc
     * comes from libvmm, ispcore has no call of it). Only on request, to avoid noise. */
    if (getenv("ISP_SHIM_ALL") != NULL)
        fprintf(stderr, "isp_shim: ioctl fd=%d (%s) 0x%08lx: type '%c' nr=%u size=%u\n",
                fd, fd_dev(fd), request, (char)IOC_TYPE(request),
                (unsigned)IOC_NR(request), (unsigned)IOC_SIZE(request));

    /* Other commands (neither ISP nor VPSS) are passed through without a look: the shim must be invisible
     * to the encoder, vmm, i2c and everything else. */
    if (IOC_TYPE(request) != 'i')
        return real_ioctl(fd, request_signed, arg);

    for (unsigned i = 0; i < NFIXUPS; i++) {
        if (request != fixups[i].from)
            continue;

        if (verbose || !reported[i]) {
            fprintf(stderr, "isp_shim: %s: 0x%08lx (%u B) -> 0x%08lx (%u B)%s\n",
                    fixups[i].what, fixups[i].from, (unsigned)IOC_SIZE(fixups[i].from),
                    fixups[i].to, (unsigned)IOC_SIZE(fixups[i].to),
                    verbose ? "" : " [silent from now on]");
            reported[i] = 1;
        }

        /* The driver needs more than the library allocated for the structure: we give it our own
         * buffer and then copy back exactly as much as the library expects.
         * This way the driver does not run past the boundary of foreign memory. */
        const unsigned from_size = (unsigned)IOC_SIZE(fixups[i].from);
        if (fixups[i].need_bytes > from_size) {
            unsigned char big[256];
            if (fixups[i].need_bytes > sizeof big) {
                fprintf(stderr, "isp_shim: %s needs %u B, the buffer is too small\n",
                        fixups[i].what, fixups[i].need_bytes);
                return real_ioctl(fd, (int)fixups[i].to, arg);
            }
            memset(big, 0, sizeof big);
            if (arg)
                memcpy(big, arg, from_size);

            int rc = real_ioctl(fd, (int)fixups[i].to, big);

            if (arg)
                memcpy(arg, big, from_size);
            return rc;
        }

        return real_ioctl(fd, (int)fixups[i].to, arg);
    }

    return real_ioctl(fd, request_signed, arg);
}
