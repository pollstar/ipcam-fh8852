/*
 * viprobe.c — CAPTURE probe: sensor -> ISP -> VPSS.
 *
 * The firstframe probe got the encoder to START_RECV_PIC, and it waits for a picture. There is no picture
 * because the input is not running: sensor and ISP. This probe brings up exactly the input and
 * checks whether frames started — by the ISP counters in /proc/driver/isp.
 *
 * Why a separate file rather than a continuation of firstframe: that one already works and links
 * only with libdsp/libvmm, while here libisp/libispcore are needed (and with them a wrapper over
 * __assert). There is no reason to break a working probe for a new one — each has its own main().
 *
 *   custom/tools/build.sh viprobe       build
 *   custom/tools/probe_run.sh viprobe   upload to the camera and run
 *
 * The call order is not guesswork but taken from the decompilation of the stock _media_driver_config
 * (ipcam, function at address 0x30d99c). There it is:
 *
 *   FH_SYS_Init
 *   FH_VPSS_SetViAttr(&{width, height})      <- exactly two words, see below
 *   FH_VPSS_SetChnAttr(chn, &{w, h}) + OpenChn + SetVOMode   per channel
 *   API_ISP_MemInit(width, height)
 *   API_ISP_SensorRegCb(0, sensor_if)
 *   API_ISP_SensorInit()
 *   [sensor reset via GPIO: 0 -> 10 ms -> 1]
 *   API_ISP_SetSensorFmt(0x203)
 *   API_ISP_Init()
 *   API_ISP_SensorKick()
 *
 * An important result of the same analysis: on stock the ISP and VPSS run at 1920x1080, not at
 * 2560x1440. The constants 1920/1080 are hard-coded in ipcam for our sensor_id, and the stock
 * venc_width0=2560x1440 is an upscale on VPSS channel 2. The cv2003 sensor cannot do more than
 * 1080p: it has exactly four mode tables, all 1080p.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>

#include "isp/isp_sensor_if.h"

/* ---------------------------------------------------------------- SDK prototypes */

extern int FH_SYS_Init_Pre(void);
extern int FH_SYS_Init(void);

/* FH_VPSS_SetViAttr takes a pointer to TWO words {width, height} — this is not ISP_VI_ATTR_S.
 * Established twice: from the libdsp code (it copies only [r0] and [r0,#4] into the ioctl buffer) and from
 * the stock ipcam, which puts exactly width and height from its configuration on the stack
 * and passes the address of this pair. */
struct vpss_vi_attr { uint32_t width, height; };
extern int FH_VPSS_SetViAttr(struct vpss_vi_attr *attr);
extern int FH_VPSS_Enable(int chn);

/* SetChnAttr: channel + pair {width, height}; libdsp packs them into a 12-byte buffer
 * _IORW('V',8,12) — confirmed both by the libdsp analysis and by the call in ipcam. */
struct vpss_chn_attr { uint32_t width, height; };
extern int FH_VPSS_SetChnAttr(int chn, struct vpss_chn_attr *attr);
extern int FH_VPSS_OpenChn(int chn);
extern int FH_VPSS_SetVOMode(int chn, int mode);

extern int API_ISP_MemInit(uint32_t width, uint32_t height);
extern int API_ISP_SensorRegCb(uint32_t id, struct isp_sensor_if *sensor);
extern int API_ISP_SensorInit(void);
extern int API_ISP_SetSensorFmt(uint32_t format);
extern int API_ISP_Init(void);
extern int API_ISP_SensorKick(void);
extern int API_ISP_Exit(void);

/* Our sensor driver (cv2003_sensor.c). */
extern struct isp_sensor_if *Sensor_Create(void);

/* ------------------------------------------------------------------- parameters */

/* What the sensor outputs and what the ISP runs on. This is the real camera frame. */
#define VI_WIDTH   1920
#define VI_HEIGHT  1080

/* Channel 0 is at sensor size. On stock channel 2 upscales to 2560x1440; we touch it
 * only when asked, to show that "4 MP" is interpolation. */
#define UP_WIDTH   2560
#define UP_HEIGHT  1440

/* Sensor reset: GPIO 13 (from the stock config, see doc/stock-firmware.md → "Hardware parameters").
 * We work through sysfs, as ipcam does (it does not go into /dev/mem either). */
#define SENSOR_RESET_GPIO  13

static int fails;

static void step(const char *what, int rc)
{
    if (rc == 0) {
        printf("  ok    %s\n", what);
    } else {
        printf("  FAIL  %s: rc=%d (0x%08x)\n", what, rc, (unsigned)rc);
        fails++;
    }
}

/* ------------------------------------------------------------- hardware reset */

static int gpio_write(int gpio, int value)
{
    char path[64];
    /* Name as in the stock ipcam: /sys/class/gpio/GPIO<N>/value (not gpio<N>, see doc/stock-firmware.md). */
    snprintf(path, sizeof path, "/sys/class/gpio/GPIO%d/value", gpio);

    int fd = open(path, O_WRONLY);
    if (fd < 0)
        return -1;
    int rc = write(fd, value ? "1" : "0", 1) == 1 ? 0 : -1;
    close(fd);
    return rc;
}

/*
 * Hardware reset of the sensor before the mode is written.
 *
 * The stock ipcam does it right before API_ISP_SetSensorFmt: gpio 0, usleep(10000),
 * gpio 1. If the GPIO is unavailable (not exported), that is no reason to stop:
 * the sensor usually answers without a reset too — we have already read the Chip ID from it. So
 * we warn and go on, but we say so out loud: with a strange picture
 * the first thing to look at is whether the reset went through.
 */
static void sensor_reset(void)
{
    printf("\n== 2. Sensor reset (GPIO %d)\n", SENSOR_RESET_GPIO);

    if (gpio_write(SENSOR_RESET_GPIO, 0) != 0) {
        printf("  skip  GPIO %d is unavailable, no reset.\n"
               "        Export it: echo %d > /sys/class/gpio/export\n",
               SENSOR_RESET_GPIO, SENSOR_RESET_GPIO);
        return;
    }
    usleep(10000);                       /* the same 10 ms as on stock */
    if (gpio_write(SENSOR_RESET_GPIO, 1) != 0) {
        printf("  FAIL  the sensor is still in reset: GPIO %d did not return to 1\n",
               SENSOR_RESET_GPIO);
        fails++;
        return;
    }
    usleep(10000);
    printf("  ok    reset done (0 -> 10 ms -> 1)\n");
}

/* ----------------------------------------------------------------- ISP state */

/* Prints /proc/driver/isp — it shows whether frames started: it has the
 * PIC_START/PIC_END counters, frame rate and sensor version. */
static void show_isp_proc(const char *when)
{
    printf("\n--- /proc/driver/isp (%s) ---\n", when);

    FILE *f = fopen("/proc/driver/isp", "r");
    if (!f) {
        printf("  cannot be read: is isp.ko loaded?\n");
        return;
    }
    char line[256];
    while (fgets(line, sizeof line, f))
        printf("  %s", line);
    fclose(f);
}

/* Extract a number from /proc/driver/isp by its label. -1 if not found. */
static long isp_counter(const char *key)
{
    FILE *f = fopen("/proc/driver/isp", "r");
    if (!f)
        return -1;

    char line[256];
    long val = -1;
    const size_t klen = strlen(key);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, key, klen) != 0)
            continue;
        const char *p = line + klen;
        while (*p && (*p == ':' || *p == ' ' || *p == '\t'))
            p++;
        val = strtol(p, NULL, 10);
        break;
    }
    fclose(f);
    return val;
}

/* ------------------------------------------------------------------ the probe itself */

int main(int argc, char **argv)
{
    int do_upscale = 0, skip_vpss = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--upscale") == 0)
            do_upscale = 1;
        else if (strcmp(argv[i], "--no-vpss") == 0)
            skip_vpss = 1;          /* skip steps 3-4: check the ISP separately (colorbar) */
        else
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
    }

    setvbuf(stdout, NULL, _IONBF, 0);

    printf("== capture probe for ST426-8M: sensor cv2003 -> ISP -> VPSS\n");
    printf("   Input: %ux%u (all that cv2003 can do).%s\n", VI_WIDTH, VI_HEIGHT,
           do_upscale ? " Plus an upscale channel 2560x1440." : "");
    printf("   Writes nothing to the card; the hardware is released on exit.\n");

    show_isp_proc("before the start");

    /* 1. MPP. We do not call Init_Post here: it stumbles on GET_SYS_SIZE (see firstframe),
     * and capture does not need it anyway — system memory is needed by the encoder, not the input. */
    printf("\n== 1. MPP initialization\n");
    step("FH_SYS_Init_Pre", FH_SYS_Init_Pre());
    step("FH_SYS_Init",     FH_SYS_Init());
    if (fails) {
        printf("\nMPP did not start, no point in going on. Check lsmod: vmm, isp, enc.\n");
        return 1;
    }

    /* 2. Sensor reset — before the ISP starts configuring it. */
    sensor_reset();

    /* 3. VPSS input: what frame will come from the ISP. */
    /* Which MPP devices libdsp managed to open: if VPSS commands go to fd 0,
     * then it did not open its own device, and fixing the command number is useless. */
    {
        printf("\n-- devices open after FH_SYS_Init --\n");
        for (int fd = 0; fd < 24; fd++) {
            char link[32], tgt[64];
            snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
            const ssize_t n = readlink(link, tgt, sizeof tgt - 1);
            if (n <= 0)
                continue;
            tgt[n] = 0;
            if (strstr(tgt, "/dev/"))
                printf("   fd %-2d  %s\n", fd, tgt);
        }
    }

    printf("\n== 3. VPSS input\n");
    struct vpss_vi_attr vi = { .width = VI_WIDTH, .height = VI_HEIGHT };
    if (skip_vpss) {
        printf("   skipped (--no-vpss): testing the ISP alone\n");
    } else {
    step("FH_VPSS_SetViAttr", FH_VPSS_SetViAttr(&vi));
    step("FH_VPSS_Enable(0)", FH_VPSS_Enable(0));

    /* 4. VPSS channels. Channel 0 is one to one with the sensor; channel 2 is an upscale, as on stock.
     * SetVOMode on stock: 1 for ordinary channels, 5 for the upscale channel. What these
     * modes mean the vendor does not say — we take the stock values as they are. */
    printf("\n== 4. VPSS channels\n");
    struct vpss_chn_attr ch0 = { .width = VI_WIDTH, .height = VI_HEIGHT };
    step("SetChnAttr(0)", FH_VPSS_SetChnAttr(0, &ch0));
    step("OpenChn(0)",    FH_VPSS_OpenChn(0));
    step("SetVOMode(0,1)", FH_VPSS_SetVOMode(0, 1));

    if (do_upscale) {
        struct vpss_chn_attr ch2 = { .width = UP_WIDTH, .height = UP_HEIGHT };
        step("SetChnAttr(2) 2560x1440", FH_VPSS_SetChnAttr(2, &ch2));
        step("OpenChn(2)",              FH_VPSS_OpenChn(2));
        step("SetVOMode(2,5)",          FH_VPSS_SetVOMode(2, 5));
    }

    }   /* end of the VPSS block (--no-vpss) */

    /* 5. ISP and sensor. The order is strictly stock: memory -> driver -> preliminary
     * initialization -> format -> ISP run -> start of the sensor stream. */
    printf("\n== 5. ISP and sensor\n");
    step("API_ISP_MemInit", API_ISP_MemInit(VI_WIDTH, VI_HEIGHT));

    struct isp_sensor_if *sensor = Sensor_Create();
    if (!sensor) {
        printf("  FAIL  Sensor_Create returned NULL\n");
        return 1;
    }
    printf("  ok    sensor driver: %s\n", sensor->name ? sensor->name : "(no name)");

    step("API_ISP_SensorRegCb", API_ISP_SensorRegCb(0, sensor));
    step("API_ISP_SensorInit",  API_ISP_SensorInit());
    step("API_ISP_SetSensorFmt(FORMAT_1080P25)", API_ISP_SetSensorFmt(0x0203));
    step("API_ISP_Init",        API_ISP_Init());
    step("API_ISP_SensorKick",  API_ISP_SensorKick());

    if (fails) {
        printf("\nThe input did not start. See dmesg: the MPP drivers state the reason in plain\n"
               "text, including the field name and the allowed range.\n");
        show_isp_proc("after the failure");
        API_ISP_Exit();
        return 1;
    }

    /* 6. Whether frames started. This is the answer: so far /proc/driver/isp had
     * "Sensor FPS: 0/1" and a zero PIC_START counter. */
    printf("\n== 6. Are frames arriving\n");

    const char *key = "ISPP PIC_START Count";
    long before = isp_counter(key);
    printf("  frame counter before waiting: %ld\n", before);

    sleep(2);

    long after = isp_counter(key);
    printf("  frame counter after 2 s:      %ld\n", after);

    if (before < 0 || after < 0) {
        printf("  no \"%s\" line in /proc/driver/isp, check by eye below\n", key);
    } else if (after > before) {
        printf("  ARRIVING: +%ld frames in 2 s (~%.1f fps). Capture works.\n",
               after - before, (after - before) / 2.0);
    } else {
        printf("  NO frames: the counter does not grow.\n");
        printf("  Where to look: dmesg (MIPI/ISP errors), Sensor FPS below,\n"
               "  and whether the GPIO reset passed (step 2).\n");
        fails++;
    }

    show_isp_proc("after the start");

    /* Clean up after ourselves: the ISP holds the allocated memory and the sensor stream. */
    printf("\n== 7. Stopping\n");
    step("API_ISP_Exit", API_ISP_Exit());

    printf("\n== result: %s\n", fails ? "there were failures, see above" : "frames are arriving");
    return fails ? 1 : 0;
}
