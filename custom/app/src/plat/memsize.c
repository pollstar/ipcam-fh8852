/* How much memory the ISP really asks for: API_ISP_GetBuffSize without allocation.
 * The goal is to separate "the library computes garbage" from "something reasonable can't be allocated".
 * 478187776 from dmesg = 0x1C80_0000; we compare with what the library itself computes. */
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

extern int API_ISP_GetBuffSize(uint32_t width, uint32_t height);

int main(void)
{
    static const struct { uint32_t w, h; const char *what; } cases[] = {
        { 1920, 1080, "our mode (all that cv2003 can do)" },
        { 2560, 1440, "stock upscale of channel 2" },
        {  640,  480, "small, to check the scaling" },
    };

    printf("mmz pool: 26 MiB (0xA2580000~0xA3F7FFFF)\n");
    printf("from dmesg: mmb_alloc(isp, 478187776) = %.1f MiB\n\n", 478187776.0 / 1048576.0);

    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const int sz = API_ISP_GetBuffSize(cases[i].w, cases[i].h);
        printf("  %4ux%-4u  %11d bytes", cases[i].w, cases[i].h, sz);
        if (sz > 0)
            printf("  = %7.2f MiB  %s", sz / 1048576.0,
                   (unsigned)sz <= 26u * 1048576u ? "fits" : "DOES NOT FIT");
        else
            printf("  (error)");
        printf("   [%s]\n", cases[i].what);
    }
    return 0;
}
