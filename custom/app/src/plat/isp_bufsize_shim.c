/* Intercepting isp_core_get_buf_size: the ISP buffer size arrives with garbage in the upper
 * half-word, and because of that all ISP memory allocation is doomed.
 *
 * Why this function. API_ISP_MemInit (libisp, 0x5a84) takes the size like this:
 *
 *     5af4:  bl  isp_core_get_buf_size   <- size in r0
 *     5b1c:  str ip, [lr, #8]            <- puts it into the descriptor, field +8
 *     5b20:  bl  buffer_malloc_withname
 *
 * Field +8 is exactly what isp_malloc (libispcore, 0x124f0) considers the pool size:
 * free size there is computed as [r0+0] + [r0+8] - pointer. With garbage in the upper
 * half-word the sum base+size overflows 32 bits, becomes LESS than the base, and the allocator
 * refuses any request — the log showed refusals even for 128 bytes.
 *
 * API_ISP_GetBuffSize (0x5b6c) is a thin wrapper over the same function, so the interception
 * covers both paths at once.
 *
 * Why the interception works: libisp calls it through the PLT, and a symbol from the main binary
 * takes precedence over the library one. We get the real one via dlsym(RTLD_NEXT).
 *
 * How much exactly is needed was taken from STOCK, not derived by formula. With ipcam running
 * (frames flowing: PIC_START 3758, Sensor FPS 24.92) /proc/driver/vmm shows:
 *
 *     BLOCK05: phys(0xA2F20000~0xA3211FFF), size: 3016KB, name: "isp"
 *
 * i.e. 3 088 384 bytes (754 pages of 4 KiB) for 1920x1080. That is what we take.
 *
 * The rule "upper half-word is garbage, lower one is correct" did NOT PASS the check against the reference: it
 * gave 12...60 KiB, i.e. 50-250 times less than needed. The allocator accepted such a size
 * (the isp_malloc refusals disappeared), but the buffer would not have been enough for real frames.
 * Leaving such a "fix" would have been worse than an obvious error.
 *
 * Why it differs at all: stock is built with ISP V1.1.1 17.0.x and linked statically
 * (there are no stock .so files on the camera at all, /usr/app/lib contains only a README), while our
 * libraries are V1.1.0.P12. These are different SDK branches, hence the mismatch of ioctl commands,
 * because of which Buffer_ModuleBufferSizeCacluate does not get the module sizes.
 *
 * A limitation to keep in mind: the 3016 KiB were taken for 1920x1080 with the stock
 * channel layout. For another resolution the value will differ, and we have no formula —
 * so for unknown frame sizes we scale in proportion to area and
 * report it in the log.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <dlfcn.h>

/* The mmz pool of this board: 26 MiB, 0xA2580000~0xA3F7FFFF (/proc/driver/vmm). */
#define MMZ_POOL_BYTES  (26u * 1024u * 1024u)

/* Reference taken from the working stock ipcam: the "isp" block in /proc/driver/vmm. */
#define ETALON_ISP_BYTES  (3016ul * 1024ul)   /* 3 088 384 bytes, 754 pages */
#define ETALON_W          1920u
#define ETALON_H          1080u

static int (*real_get_buf_size)(uint32_t width, uint32_t height);
static int reported;

int isp_core_get_buf_size(uint32_t width, uint32_t height)
{
    if (!real_get_buf_size) {
        real_get_buf_size = (int (*)(uint32_t, uint32_t))
                            dlsym(RTLD_NEXT, "isp_core_get_buf_size");
        if (!real_get_buf_size) {
            fprintf(stderr, "isp_bufsize: the real isp_core_get_buf_size not found\n");
            return -1;
        }
    }

    const int raw = real_get_buf_size(width, height);
    const uint32_t v = (uint32_t)raw;

    /* The size is within the pool — the library computed it correctly, we don't interfere. */
    if (raw > 0 && v <= MMZ_POOL_BYTES)
        return raw;

    /* Otherwise substitute the stock reference, scaling by frame area if needed. */
    unsigned long want = ETALON_ISP_BYTES;
    const unsigned long px = (unsigned long)width * height;

    if (px != (unsigned long)ETALON_W * ETALON_H) {
        want = (unsigned long)((double)ETALON_ISP_BYTES * px /
                               ((double)ETALON_W * ETALON_H));
        want = (want + 4095ul) & ~4095ul;           /* round up to a page */
        fprintf(stderr, "isp_bufsize: %ux%u differs from the reference %ux%u, "
                "scaling by area to %lu bytes (we do not have the vendor formula)\n",
                width, height, ETALON_W, ETALON_H, want);
    }

    if (want > MMZ_POOL_BYTES) {
        fprintf(stderr, "isp_bufsize: need %lu bytes, but the pool has only %u, "
                "leaving as is so that the error is explicit\n",
                want, MMZ_POOL_BYTES);
        return raw;
    }

    if (!reported) {
        fprintf(stderr, "isp_bufsize: %ux%u -> 0x%08x (garbage) replaced with %lu bytes "
                "(%lu KiB, stock reference)\n",
                width, height, v, want, want / 1024ul);
        reported = 1;
    }
    return (int)want;
}

/* ------------------------------------------------- tracing the steps of isp_core_init
 * isp_core_init goes to a common exit (LINE:710) without printing which step failed:
 * two branches (after isp_core_alloc_buf_addr and after common_init) go there silently.
 * We intercept both functions plus isp_startup and print the real return codes.
 * All three are declared GLOBAL, so the interception works the same way as for ioctl.
 */
#define TRACE_WRAP(name, ...)                                                   \
    static int (*real_##name)(__VA_ARGS__);                                     \
    static void init_##name(void)                                               \
    {                                                                           \
        if (!real_##name)                                                       \
            real_##name = (int (*)(__VA_ARGS__))dlsym(RTLD_NEXT, #name);        \
    }

TRACE_WRAP(common_init, void *)
TRACE_WRAP(isp_startup, void *, void *)

static int trace_on(void) { return getenv("ISP_SHIM_TRACE_INIT") != NULL; }

/* isp_core_alloc_buf_addr is intercepted in isp_alloc_shim.c: both the bypass
 * and the tracing are there — the linker would not accept two implementations of it. */

int common_init(void *ctx)
{
    init_common_init();
    if (!real_common_init)
        return -1;
    const int rc = real_common_init(ctx);
    if (trace_on())
        fprintf(stderr, "isp_trace: common_init(%p) = %d (0x%08x)%s\n",
                ctx, rc, (unsigned)rc, rc ? "  <-- REJECTED" : "");
    return rc;
}

int isp_startup(void *a, void *b)
{
    init_isp_startup();
    if (!real_isp_startup)
        return -1;
    const int rc = real_isp_startup(a, b);
    if (trace_on())
        fprintf(stderr, "isp_trace: isp_startup(%p, %p) = %d (0x%08x)%s\n",
                a, b, rc, (unsigned)rc, rc ? "  <-- REJECTED" : "");
    return rc;
}

/* Buffer_TotalSizeCacluate — this is what decides the fate of alloc_buf_addr:
 *
 *   1805c:  bl  Buffer_TotalSizeCacluate   <- how much is NEEDED
 *   18060:  ldr r3, [r5, #8]               <- how much there IS (our reference)
 *   18068:  cmp r0, r3
 *   18070:  bhi ...                        <- more is needed -> "not get enough buffer"
 *
 * It computes from the global table of module sizes, which
 * Buffer_ModuleBufferSizeCacluate fills with ioctl requests — i.e. from garbage. We look at what
 * comes out and, if needed, clamp it to the reference: otherwise the check will never pass.
 */
static int (*real_total_size)(void *);
static int total_reported;

int Buffer_TotalSizeCacluate(void *desc)
{
    if (!real_total_size)
        real_total_size = (int (*)(void *))dlsym(RTLD_NEXT, "Buffer_TotalSizeCacluate");
    if (!real_total_size)
        return -1;

    const int rc = real_total_size(desc);
    const uint32_t v = (uint32_t)rc;

    /* THIS VALUE MUST NOT BE CLAMPED. Learned the hard way: substituting the reference (3016 KiB)
     * got alloc_buf_addr further, after which the camera hung — the kernel
     * stopped responding (ping with losses, ports closed), a power cycle was needed.
     * The reason is clear: the library counts buffers by its own table, and if told
     * "there is enough space", it will lay the buffers out at addresses beyond the allocation and
     * write into foreign memory. In this sense the "not get enough buffer" refusal is a protection.
     *
     * So there are only diagnostics here: we show how much the library really
     * wants. Enabled by ISP_SHIM_TRACE_INIT.
     */
    if (trace_on() && !total_reported) {
        fprintf(stderr, "isp_trace: Buffer_TotalSizeCacluate = %d (0x%08x), "
                "stock reference %lu bytes%s\n",
                rc, (unsigned)v, ETALON_ISP_BYTES,
                (rc > 0 && v <= ETALON_ISP_BYTES) ? "" : "  <-- does not fit");
        total_reported = 1;
    }
    return rc;
}

/* ------------------------------------------- tracing the substeps of isp_startup
 * After bypassing alloc_buf_addr the crash moved inside isp_startup: common_init
 * completes (returned 0), while isp_startup itself never returns. We intercept its
 * five subfunctions to see on which one it breaks off. All of them are GLOBAL.
 */
#define STARTUP_TRACE(name)                                                      \
    static int (*real_##name)(void *);                                           \
    int name(void *a)                                                            \
    {                                                                            \
        if (!real_##name)                                                        \
            real_##name = (int (*)(void *))dlsym(RTLD_NEXT, #name);              \
        if (!real_##name)                                                        \
            return -1;                                                           \
        if (trace_on())                                                          \
            fprintf(stderr, "isp_trace:   -> " #name "(%p)\n", a);               \
        const int rc = real_##name(a);                                           \
        if (trace_on())                                                          \
            fprintf(stderr, "isp_trace:   <- " #name " = %d\n", rc);             \
        return rc;                                                               \
    }

STARTUP_TRACE(isp_startup_pkg_init)
STARTUP_TRACE(isp_startup_Isp_SetMode)
STARTUP_TRACE(isp_startup_Ispp_Init)
STARTUP_TRACE(isp_startup_Ispf_Init)
STARTUP_TRACE(isp_startup_Chip_Adapt_Init)

/* isp_core_get_buffer_address: fills fields isp_core+0x1340..0x1398,
 * which isp_startup_pkg_init then reads.
 *
 * Takes a 72-byte structure from the driver with command 0x40486940, calls
 * _MEM_MAP nine times and hands the result back via 0x4048693f. The shim replaces
 * both commands with the 4-byte 0x4004694{0,f}, which the driver knows, but those
 * fill only 4 bytes of 72 — the rest stays stack garbage.
 *
 * The trace shows what exactly ends up in the fields after the call.
 */
extern unsigned char isp_core[];

static int (*real_isp_core_get_buffer_address)(void);

int isp_core_get_buffer_address(void)
{
    if (!real_isp_core_get_buffer_address)
        real_isp_core_get_buffer_address =
            (int (*)(void))dlsym(RTLD_NEXT, "isp_core_get_buffer_address");
    if (!real_isp_core_get_buffer_address)
        return -1;

    const int rc = real_isp_core_get_buffer_address();

    if (trace_on()) {
        static const unsigned fields[] = {
            0x1340, 0x1350, 0x1354, 0x1360, 0x1364,
            0x1370, 0x137c, 0x1380, 0x1398,
        };
        fprintf(stderr, "isp_trace: isp_core_get_buffer_address() = %d (0x%08x)\n",
                rc, (unsigned)rc);
        for (unsigned i = 0; i < sizeof fields / sizeof *fields; i++) {
            const uint32_t v = *(const uint32_t *)(isp_core + fields[i]);
            fprintf(stderr, "isp_trace:   [0x%04x] = 0x%08x\n", fields[i], v);
        }
    }
    return rc;
}

/* isp_core_set_mode: puts the packet mode into isp_core+0x1398, reading it from the
 * driver with command 0x40046932 (the write is 0x40046935). The driver knows
 * both commands. It is called from API_ISP_MemInit, which succeeds for us —
 * so the mode must be set, yet the field holds a heap address.
 * The trace shows whether it is called and what it returns.
 */
static int (*real_isp_core_set_mode)(int);

int isp_core_set_mode(int mode)
{
    if (!real_isp_core_set_mode)
        real_isp_core_set_mode = (int (*)(int))dlsym(RTLD_NEXT, "isp_core_set_mode");
    if (!real_isp_core_set_mode)
        return -1;

    const int rc = real_isp_core_set_mode(mode);

    /* The driver answers the mode read (nr=50) with a stub: it accepts the command,
     * writes nothing into the buffer, returns 0. So uninitialised stack ends up
     * in 0x1398 and 0x13ac, and pkg_init selects a branch by it.
     *
     * The stock isp_core_set_mode does not go to the driver at all: it writes
     * the constant 3 into three fields (0x1580/0x15a8/0x15d0 of its layout).
     *
     * This constant CANNOT be carried over to us — verified on hardware. Our
     * pkg_init handles only modes 0, 1, 2 and 4:
     *     cmp lr,#1     -> branch 1
     *     bics r6,lr,#2 -> branch 0/2 (taken when lr ∈ {0,2})
     *     cmp lr,#4     -> branch 4
     * With lr = 3 none of them fires, the common path is taken, reading
     * the zero 0x1350 and crashing. Substituting 3 did not remove the crash.
     *
     * Mode 4 looked like a way round: it reads only five fields and does not
     * touch 0x1350. But it dereferences them too (str r4,[r2,#4] and on),
     * and they are zeros — the same crash, only at another address. The problem is not the
     * mode: the pointers themselves are empty, see [[st426-isp-core-mappings]].
     *
     * The switch is kept as a record of the test; it is of no use.
     */
    if (getenv("ISP_SHIM_MODE3")) {
        uint32_t *const m = (uint32_t *)(isp_core + 0x1398);
        const uint32_t was = *m;
        *m = 3;
        if (trace_on())
            fprintf(stderr, "isp_trace: isp_core_set_mode(%d) = %d, "
                    "[0x1398] 0x%08x -> 3 (as in stock)\n", mode, rc, was);
        return rc;
    }

    if (trace_on())
        fprintf(stderr, "isp_trace: isp_core_set_mode(%d) = %d, "
                "[0x1398] is now 0x%08x\n",
                mode, rc, *(const uint32_t *)(isp_core + 0x1398));
    return rc;
}
