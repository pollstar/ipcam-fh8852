/* Bypassing isp_core_alloc_buf_addr: we allocate ISP memory ourselves, following the stock reference layout.
 *
 * Why. The real alloc_buf_addr refuses ("isp core init not get enough buffer")
 * because Buffer_TotalSizeCacluate from our branch (V1.1.0.P12) computes with formulas
 * that don't agree with this hardware (V1.1.1 17.0.x), and asks for hundreds of megabytes with a 26 MiB pool.
 * Clamping its result is not allowed — the camera hangs hard (checked, see
 * doc/fullhan-api.md). So we don't fix the calculation but go around it: the layout of a working system
 * is known exactly, taken twice from a live stock (/proc/driver/vmm and remap_pfn_range).
 *
 * What the real function (0x18028) does, according to the analysis:
 *   1. isp_core_init_alloc, then three size calculations;
 *   2. the check "needed <= available" — this is where it refuses;
 *   3. Buffer_Malloc — lays out the buffers, writing their descriptors into the main ISP
 *      structure starting at offset 0x13d4 (then 0x1404, 0x1500, 0x1514);
 *   4. four ioctls: nr=4 (write 120 b), nr=32, nr=5 (read 120 b), nr=51 — all
 *      match the driver's table;
 *   5. isp_core_set_addr_to_reg — translates the addresses through __get_phy_addr and spreads them
 *      over 17 ISP registers (0xdc, 0xe4, 0x430, 0x438, 0x440, 0x504, 0x554, 0x71c, 0x804,
 *      0x854, 0xa00, 0xb10, 0xd04, 0xe40, 0xe44, 0xe48, 0xe4c) in both mappings.
 *
 * __get_phy_addr(p) = *(uint32*)p, i.e. a buffer descriptor begins with the physical
 * address — exactly as buffer_malloc_withname returns: {paddr, vaddr, size}.
 *
 * IMPORTANT, what this substitution does NOT do: it does not fix the calculation of the buffer count. If
 * the library later needs more buffers than we have laid out, it will run past the boundary.
 * So we allocate exactly the reference 3016 KiB as one block named "isp" — like stock — and
 * at the first sign that this is too little, it is better to get an honest refusal.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <dlfcn.h>

/* Stock reference: the "isp" block in /proc/driver/vmm with ipcam running. */
#define ISP_BLOCK_BYTES  (3016u * 1024u)    /* 3 088 384 */
#define ISP_BLOCK_ALIGN  0x10000u           /* as the SDK itself asks: 64 KiB */

/* SDK buffer descriptor: {physical address, virtual, size} — paddr is the first field,
 * which is what __get_phy_addr reads. */
struct sdk_buf { uint32_t paddr, vaddr, size; };

extern int buffer_malloc_withname(uint32_t out[3], uint32_t size, uint32_t align,
                                  const char *name);
extern int isp_core_set_addr_to_reg(void);
extern int isp_core_get_buffer_address(void);

/* The main ISP structure: an exported variable of libispcore, 10904 bytes. */
extern unsigned char isp_core[];

/* The buffer count per module and the table of their sizes — both from libispcore. */
extern void Buffer_GetBufferNum(void *desc);
extern uint32_t core_size[];

static int (*real_alloc_buf_addr)(void *, unsigned, unsigned);

int isp_core_alloc_buf_addr(void *ctx, unsigned width, unsigned height)
{
    if (!real_alloc_buf_addr)
        real_alloc_buf_addr = (int (*)(void *, unsigned, unsigned))
                              dlsym(RTLD_NEXT, "isp_core_alloc_buf_addr");

    /* By default we substitute nothing: the bypass is enabled explicitly. */
    if (!getenv("ISP_SHIM_ALLOC")) {
        if (!real_alloc_buf_addr)
            return -1;
        const int rc0 = real_alloc_buf_addr(ctx, width, height);
        if (getenv("ISP_SHIM_TRACE_INIT"))
            fprintf(stderr, "isp_trace: isp_core_alloc_buf_addr(%p, %u, %u) = %d (0x%08x)%s\n",
                    ctx, width, height, rc0, (unsigned)rc0, rc0 ? "  <-- REJECTED" : "");
        return rc0;
    }

    uint32_t out[3] = { 0, 0, 0 };
    const int rc = buffer_malloc_withname(out, ISP_BLOCK_BYTES, ISP_BLOCK_ALIGN, "isp");
    if (rc != 0 || out[0] == 0) {
        fprintf(stderr, "isp_alloc: buffer_malloc_withname(%u) = %d, paddr=0x%08x: "
                "failed to allocate the reference block\n", ISP_BLOCK_BYTES, rc, out[0]);
        return rc ? rc : -1;
    }

    fprintf(stderr, "isp_alloc: isp block allocated: paddr=0x%08x vaddr=0x%08x size=%u "
            "(%u KiB, stock reference)\n", out[0], out[1], out[2], out[2] / 1024u);
    fprintf(stderr, "isp_alloc: stock keeps this block at 0xa2f20000, address match: "
            "%s\n", out[0] == 0xa2f20000u ? "EXACT" : "no (the pool is laid out differently)");

    /* Descriptor layout. We no longer make up the shares: the buffer count and module sizes
     * we ask the library itself — Buffer_GetBufferNum (16 words) and the exported
     * table core_size (18 words). Taken on hardware with the bufmap probe:
     *
     *   [ 0] 2073600 x1   <- frame Y, exactly 1920*1080
     *   [ 1]  129664 x1      statistics
     *   [ 2]  129664 x1      statistics
     *   [ 3]  691200 x0   <- 0 buffers, but the stock reference corresponds to 1 (see below)
     *   [ 4]     128 x1,  [ 5] 2048 x1,  [ 6] 256 x3,  [ 9] 7680 x1,  [13] 20480 x1
     *
     * The sum of products = 2 364 032. The stock reference is 3 088 384. The difference 724 352 is almost
     * equal to module [3] (691 200), and the remaining 33 152 are corrections of the formula from isp_core
     * fields 0x678/0x6a0/0x6c8 with alignment to 128. So the reference adds up if
     * module [3] has one buffer rather than zero: in our library branch it is disabled.
     *
     * Descriptors are laid out in a row, each on a page boundary. The first four fields
     * (0x13d4, 0x1404, 0x1500, 0x1514) are the ones isp_core_set_addr_to_reg reads.
     */
    unsigned char *const base = (unsigned char *)&isp_core;

    uint32_t nums[16];
    memset(nums, 0, sizeof nums);
    Buffer_GetBufferNum(nums);

    /* Size for each of the four descriptors: how much the corresponding module asks for.
     * The correspondence of fields and modules is taken from the order in which set_addr_to_reg
     * uses them; the vendor publishes no exact mapping. */
    static const unsigned slot_off[4] = { 0x13d4, 0x1404, 0x1500, 0x1514 };
    static const unsigned slot_mod[4] = { 0, 1, 3, 2 };   /* frame, stats, large, stats */

    uint32_t paddr = out[0], vaddr = out[1], left = out[2];

    for (unsigned i = 0; i < 4; i++) {
        const unsigned m = slot_mod[i];
        uint32_t want = core_size[m] * (nums[m] ? nums[m] : 1u);
        want = (want + 0xfffu) & ~0xfffu;              /* up to a page */

        if (want > left) {
            fprintf(stderr, "isp_alloc: module %u needs %u, %u left: does not fit\n",
                    m, want, left);
            return -1;
        }

        struct sdk_buf *const slot = (struct sdk_buf *)(base + slot_off[i]);
        slot->paddr = paddr;
        slot->vaddr = vaddr;
        slot->size  = want;

        fprintf(stderr, "isp_alloc:   [0x%04x] module %u: paddr=0x%08x size=%-8u "
                "(core_size %u x %u)\n",
                slot_off[i], m, paddr, want, core_size[m], nums[m] ? nums[m] : 1u);

        paddr += want;
        vaddr += want;
        left  -= want;
    }

    fprintf(stderr, "isp_alloc: %u bytes of %u left unassigned\n", left, out[2]);

    /* Now the addresses can be spread over the registers — the library does that itself. */
    /* Fields isp_core+0x1338..0x1384 are filled only by isp_core_get_buffer_address,
     * and they are exactly what isp_startup_pkg_init reads. Our bypass lacks this link,
     * so the fields stay zero, pkg_init dereferences zero and crashes:
     *
     *   ldr r5,[ip,#848]   -> isp_core+0x1350 = 0
     *   add r5,r5,#456     -> 0x1c8
     *   str r5,[r1,#60]    -> write at 0x1c8 -> SIGSEGV
     *
     * Calling the real get_buffer_address is not possible: it sends 0x40486940, the shim
     * replaces it with the driver's 0x40046940, and that one is a blocking wait
     * for an interrupt (init_wait_entry/prepare_to_wait_event/schedule_timeout).
     * While the ISP is not running there is no interrupt, and the call hangs forever —
     * verified, the probe was killed by timeout, two blocks of 3016 KiB
     * stayed behind the dead process.
     *
     * DANGEROUS: filling these fields with our own mappings is NOT ALLOWED. Verified
     * on hardware — the kernel hangs hard, the camera answers neither over the network
     * nor over UART (the console is silent to input too), the watchdog timer does not
     * fire, a power cycle is required. The library maps register fields 0x1338 and
     * 0x133c itself; by substituting addresses of ordinary memory into the
     * neighbouring fields, we slip the ISP the wrong regions.
     * The real physaddrs come from a 72-byte structure returned
     * by a command that is absent from our driver.
     *
     * Left under the ISP_SHIM_MAPFILL switch only as a record of the test.
     * It must not be enabled.
     *
     * Below are the nine _MEM_MAP calls repeated from it.
     * The lengths are taken from its code and agree with the core_size table:
     * 2048 = core_size[5], 256 = core_size[6] with nums[6] = 3 — exactly three
     * calls of 256 bytes. The first two regions are registers, their physical
     * addresses are hardcoded in the library itself. The other five live in our block.
     */
    /* Packet mode: isp_startup_pkg_init reads isp_core+0x1398 FIRST and selects
     * the branch by it (cmp #1 / bics #2 / cmp #4). The value is put there by
     * isp_core_set_mode, which reads it from the driver with command 0x40046932 (the write is
     * 0x40046935; the driver knows both). It is called by API_ISP_MemInit, which succeeds
     * for us, so the mode must be set. Let's see what is there.
     */
    {
        fprintf(stderr, "isp_alloc: isp_core address = %p\n", (void *)base);
        const uint32_t mode = *(const uint32_t *)(base + 0x1398);
        const uint32_t m3ac = *(const uint32_t *)(base + 0x13ac);
        fprintf(stderr, "isp_alloc: packet mode [0x1398] = 0x%08x%s, [0x13ac] = 0x%08x\n",
                mode,
                (mode == 0 || mode == 1 || mode == 2 || mode == 4)
                    ? " (valid)" : " <-- NOT a mode, garbage",
                m3ac);
    }

    if (getenv("ISP_SHIM_MAPFILL")) {
        static const struct {
            unsigned field;      /* where to put the virtual address */
            unsigned len;        /* region length */
            unsigned long phys;  /* 0 — take from our block */
            const char *what;
        } maps[] = {
            { 0x1338,  8960, 0xe8400000ul, "ispp_reg" },
            { 0x133c, 40960, 0xe8500000ul, "isp_reg"  },
            { 0x1344,    16, 0,            "tbl-16"   },
            { 0x1354,  2048, 0,            "tbl-2048" },
            { 0x1364,   256, 0,            "tbl-256a" },
            { 0x1374,   256, 0,            "tbl-256b" },
            { 0x1384,   256, 0,            "tbl-256c" },
        };

        for (unsigned i = 0; i < sizeof maps / sizeof *maps; i++) {
            uint32_t *const slot = (uint32_t *)(base + maps[i].field);

            if (maps[i].phys) {
                /* The registers are already mapped by the library itself at an early step:
                 * if the field is filled, we leave it alone. */
                if (*slot) {
                    fprintf(stderr, "isp_alloc:   [0x%04x] %-9s already mapped: 0x%08x\n",
                            maps[i].field, maps[i].what, *slot);
                    continue;
                }
                fprintf(stderr, "isp_alloc:   [0x%04x] %-9s empty, expected a mapping\n",
                        maps[i].field, maps[i].what);
                continue;
            }

            const uint32_t take = (maps[i].len + 0xfffu) & ~0xfffu;
            if (take > left) {
                fprintf(stderr, "isp_alloc:   [0x%04x] %-9s: needs %u, %u left\n",
                        maps[i].field, maps[i].what, take, left);
                return -1;
            }

            *slot = vaddr;
            fprintf(stderr, "isp_alloc:   [0x%04x] %-9s: vaddr=0x%08x paddr=0x%08x len=%u\n",
                    maps[i].field, maps[i].what, vaddr, paddr, maps[i].len);

            paddr += take;
            vaddr += take;
            left  -= take;
        }

        fprintf(stderr, "isp_alloc: %u bytes left after laying out the tables\n", left);
    }

    const int rc2 = isp_core_set_addr_to_reg();
    fprintf(stderr, "isp_alloc: isp_core_set_addr_to_reg() = %d%s\n",
            rc2, rc2 ? "  <-- REJECTED" : "");
    if (rc2 != 0)
        return rc2;

    fprintf(stderr, "isp_alloc: workaround done, returning success instead of <not get enough buffer>\n");

    /* HOW THIS ENDS NOW: isp_core_init goes further and crashes with a segfault already in
     * the following steps (common_init / isp_startup / stat_init / Fifo_Init). The camera
     * stays intact — the crash is in user space, the kernel is silent, mmz is freed completely.
     *
     * The reason is clear: besides allocation and set_addr_to_reg, the real alloc_buf_addr
     * also fills fields in isp_core that we don't know (Buffer_Malloc lays out
     * not four descriptors but a whole array — Buffer_GetBufferNum counts the buffers,
     * and it is exactly its result that is not available to us). The following steps read these fields.
     *
     * So the bypass gets as far as memory allocation but does not replace the buffer layout
     * as a whole. To go further, the Buffer_Malloc layout is needed — either analyse it
     * next, or return to the variant with our own ioctls bypassing all of libispcore.
     */
    return 0;
}
