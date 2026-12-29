/*
 * cv2003_sensor.c — CV2003 sensor driver (MIPI, 1 lane) for the Fullhan ISP.
 *
 * The SDK contains no sensors: libisp.so only declares isp_core_sensor_install, while the
 * driver itself is a function table struct isp_sensor_if that the application passes to the ISP via
 * API_ISP_SensorRegCb(). This whole file is an implementation of that table.
 *
 * Where the numbers come from. Not from guesses: the structure of the stock driver (cv2003_mipi_sensor_if,
 * 124 bytes at address 0x5b923c in ipcam) was analysed from the image in full, and it matched
 * isp_sensor_if.h from openfullhan **slot for slot** — 31 pointers, data = NULL. That is, the vendor
 * header describes exactly the ISP build installed on this camera.
 *
 * The register tables and the gain table are moved into text files in custom/sensor/ and turned
 * into headers by a generator (custom/tools/gen_sensor_regs.py) — we don't retype
 * 208 pairs of numbers by hand.
 *
 * What the sensor can really do: 1080p ONLY. The stock ipcam has exactly four tables
 * (Sensor_Cfg_CV2003_MIPI_1080P{15,20,25,30}), their size registers give 1920x1080, and the
 * static ISP_VI_ATTR_S are 1920x1080 too. The stock venc_width0=2560x1440 is obtained
 * by upscaling in VPSS (channel 2 is set to 2560x1440 with the ISP at 1920x1080) — so the "4 MP"
 * of this camera are interpolated. This matters: chasing 1440p at the input is pointless.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

#include "isp/isp_sensor_if.h"

#include "cv2003_regs.h"
#include "cv2003_again.h"

/* Bus and address — confirmed on a live camera: the Chip ID reads at this address. */
#define CV2003_I2C_BUS   "/dev/i2c-0"
#define CV2003_I2C_ADDR  0x35

/* Chip ID. The pair 0x3003/0x3002 gives 0x2004 — this is the "real" model identifier:
 * a third-party CV2003 driver for Hisilicon (OpenIPC/openhisilicon#283) checks it too,
 * and on our sensor it reads exactly like that. The pair 0x307a/0x3138 (0x02/0x03) is what
 * the stock ipcam checked; kept as a second check because it is verified on live
 * hardware and tells revisions apart. If both match, it is definitely a CV2003. */
#define REG_CHIP_ID_HI   0x3003   /* 0x20 */
#define REG_CHIP_ID_LO   0x3002   /* 0x04 */
#define REG_CHIP_ID_A    0x307a   /* 0x02 or 0x20 */
#define REG_CHIP_ID_B    0x3138   /* 0x03 */

/* Registers the ISP uses to adjust the picture every frame. Taken from the stock driver:
 * these are literally the addresses written by its set_sns_intt / set_sns_gain /
 * set_sns_frame_height (see doc/fullhan-api.md → "The cv2003 sensor driver"). */
#define REG_EXP_HI       0x304a   /* exposure time, bits 23..16 */
#define REG_EXP_MID      0x3049   /* bits 15..8  */
#define REG_EXP_LO       0x3048   /* bits 7..0   */
#define REG_FRAME_H_HI   0x3021   /* frame height (half-lines), upper 7 bits */
#define REG_FRAME_H_LO   0x3020   /* lower 8 bits */
#define REG_AGAIN_IDX    0x3154   /* index in the analog gain table */
#define REG_DGAIN_HI     0x314d   /* digital gain, high byte */
#define REG_DGAIN_LO     0x314c   /* low byte */
#define REG_GAIN_RANGE   0x3804   /* gain range switch: 0x10 / 0x15 */
#define REG_MIRROR_FLIP  0x3028   /* bit 1 — flip, bit 0 — mirror */
#define REG_STREAM       0x3000   /* 0 — stream running (as in the tables), 1 — stopped */
/* MIPI transmission enable. The stock driver writes 1 here at the END of set_sns_fmt,
 * after a 10 ms pause, and only after that does the sensor start delivering frames — see
 * its code at address 0x386810: usleep(10000); Sensor_Write(0x3141, 1).
 * 0x3000=0 alone is not enough: with it the registers respond, but the MIPI receiver
 * sees no frames at all (checked on a live camera). */
#define REG_MIPI_EN      0x3141

/* Current state. The ISP driver is single-threaded with respect to these calls (it makes them
 * from its frame processing thread), so there are no locks here — same as in the stock one. */
static struct {
    int                        fd;        /* I2C bus descriptor, -1 if closed */
    const struct cv2003_mode  *mode;      /* selected mode, NULL before set_sns_fmt */
    unsigned                   frame_h;   /* current frame height in lines */
    unsigned                   intt;      /* last exposure time set, lines */
    unsigned                   again;     /* last gain, U.6 */
    unsigned                   flipmirror;/* bit0 flip, bit1 mirror */
    unsigned                   lane_max;  /* how many MIPI lanes the ISP allowed */
} st = { .fd = -1 };

/* --------------------------------------------------------------------------- I2C */

static int bus_open(void)
{
    if (st.fd >= 0)
        return 0;
    st.fd = open(CV2003_I2C_BUS, O_RDWR);
    if (st.fd < 0) {
        fprintf(stderr, "cv2003: не открывается %s: %s\n", CV2003_I2C_BUS, strerror(errno));
        return -1;
    }
    /* The address is given in every I2C_RDWR message, but we still set I2C_SLAVE:
     * otherwise the kernel may give the bus to another owner. */
    if (ioctl(st.fd, I2C_SLAVE, CV2003_I2C_ADDR) < 0) {
        fprintf(stderr, "cv2003: I2C_SLAVE 0x%02x: %s\n", CV2003_I2C_ADDR, strerror(errno));
        close(st.fd);
        st.fd = -1;
        return -1;
    }
    return 0;
}

static void bus_close(void)
{
    if (st.fd >= 0) {
        close(st.fd);
        st.fd = -1;
    }
}

/* 16-bit register address, 8-bit value — high byte first. */
static int reg_write(uint16_t addr, uint8_t val)
{
    if (bus_open() != 0)
        return -1;

    uint8_t buf[3] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff), val };
    struct i2c_msg m = { .addr = CV2003_I2C_ADDR, .flags = 0, .len = 3, .buf = buf };
    struct i2c_rdwr_ioctl_data d = { .msgs = &m, .nmsgs = 1 };

    if (ioctl(st.fd, I2C_RDWR, &d) < 0) {
        fprintf(stderr, "cv2003: запись 0x%04x=0x%02x: %s\n", addr, val, strerror(errno));
        return -1;
    }
    return 0;
}

static int reg_read(uint16_t addr, uint8_t *val)
{
    if (bus_open() != 0)
        return -1;

    uint8_t a[2] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff) };
    struct i2c_msg m[2] = {
        { .addr = CV2003_I2C_ADDR, .flags = 0,        .len = 2, .buf = a },
        { .addr = CV2003_I2C_ADDR, .flags = I2C_M_RD, .len = 1, .buf = val },
    };
    struct i2c_rdwr_ioctl_data d = { .msgs = m, .nmsgs = 2 };

    if (ioctl(st.fd, I2C_RDWR, &d) < 0) {
        fprintf(stderr, "cv2003: чтение 0x%04x: %s\n", addr, strerror(errno));
        return -1;
    }
    return 0;
}

/* Upload a mode table. We return an error on the first failed write: there is no point
 * continuing over a dead bus, and a half-configured sensor only confuses. */
static int regs_load(const struct cv2003_reg *regs, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        if (reg_write(regs[i].addr, regs[i].val) != 0) {
            fprintf(stderr, "cv2003: таблица оборвалась на записи %u из %u\n", i, n);
            return -1;
        }
    return 0;
}

/* --------------------------------------------------------- isp_sensor_if methods */

/* Default mode before set_sns_fmt: 25 fps, as in stock (it calls SetSensorFmt(0x203)). */
static const struct cv2003_mode *mode_default(void)
{
    for (unsigned i = 0; i < CV2003_NMODES; i++)
        if (cv2003_modes[i].format == 0x0203)
            return &cv2003_modes[i];
    return &cv2003_modes[0];
}

static const struct cv2003_mode *mode_current(void)
{
    return st.mode ? st.mode : mode_default();
}

/*
 * get_vi_attr — which frame the sensor delivers to the ISP.
 *
 * The values are not made up: these are exactly the static ISP_VI_ATTR_S stored in the stock
 * ipcam (@0x5b8f48..0x5b8f90) and referenced by its mode table. Analysed
 * from the image word by word, collected in custom/sensor/cv2003_regs.txt.
 *
 * About u16WndWidth: despite the name it is NOT the width, but the line period in clocks (5000/3000/
 * 2500/5141 depending on the mode, with an unchanged 1920 in u16PicWidth). Don't confuse it with the width.
 */
static FH_SINT32 cv2003_get_vi_attr(ISP_VI_ATTR_S *vi_attr)
{
    if (!vi_attr)
        return -1;

    const struct cv2003_mode *m = mode_current();

    memset(vi_attr, 0, sizeof *vi_attr);
    vi_attr->u16WndHeight   = m->vts;    /* lines per frame */
    vi_attr->u16WndWidth    = m->hts;    /* line period in clocks, not the width */
    vi_attr->u16InputHeight = m->height;
    vi_attr->u16InputWidth  = m->width;
    vi_attr->u16OffsetX     = 0;
    vi_attr->u16OffsetY     = 0;
    vi_attr->u16PicHeight   = m->height;
    vi_attr->u16PicWidth    = m->width;
    vi_attr->u16FrameRate   = m->fps;
    vi_attr->enBayerType    = (ISP_BAYER_TYPE)0;   /* 0 in all four modes */
    return 0;
}

/*
 * Mirror and flip. In the argument bit 0 is flip (vertical), bit 1 is mirror (horizontal), as in
 * isp_sensor_if.h; in the register it is the other way round. Taken from the stock set_flipmirror (0x386fc0), checked on frames.
 * Mirroring shifts the Bayer pattern: isp_core_flipmirror() is needed along with it.
 */
static FH_SINT32 cv2003_set_flipmirror(FH_UINT32 sensor_en_stat)
{
    uint8_t cur = 0;
    if (reg_read(REG_MIRROR_FLIP, &cur) != 0)
        return -1;

    uint8_t next = (uint8_t)((cur & ~0x03u) | (sensor_en_stat & 1u) << 1 | (sensor_en_stat >> 1 & 1u));
    if (reg_write(REG_MIRROR_FLIP, next) != 0)
        return -1;

    st.flipmirror = sensor_en_stat & 0x03u;
    return 0;
}

static FH_SINT32 cv2003_get_flipmirror(FH_UINT32 *sensor_en_stat)
{
    if (!sensor_en_stat)
        return -1;
    *sensor_en_stat = st.flipmirror;
    return 0;
}

/* This camera has no iris — a fixed-aperture lens. The method has to
 * exist (the ISP calls it without checking), so it is there and honestly does nothing. */
static FH_SINT32 cv2003_set_iris(FH_UINT32 iris)
{
    (void)iris;
    return 0;
}

/* init — only open the bus and make sure the sensor responds. The registers are uploaded
 * by set_sns_fmt: the stock driver splits it the same way. */
static FH_SINT32 cv2003_init(FH_VOID)
{
    if (bus_open() != 0)
        return -1;

    uint8_t hi = 0, lo = 0, a = 0, b = 0;
    if (reg_read(REG_CHIP_ID_HI, &hi) != 0 || reg_read(REG_CHIP_ID_LO, &lo) != 0 ||
        reg_read(REG_CHIP_ID_A,  &a)  != 0 || reg_read(REG_CHIP_ID_B,  &b)  != 0)
        return -1;

    const unsigned id = ((unsigned)hi << 8) | lo;
    if (id != 0x2004 || !((a == 0x02 || a == 0x20) && b == 0x03)) {
        fprintf(stderr, "cv2003: чужой Chip ID: 0x%04x, 0x%04x=0x%02x, 0x%04x=0x%02x\n",
                id, REG_CHIP_ID_A, a, REG_CHIP_ID_B, b);
        return -1;
    }
    return 0;
}

static FH_VOID cv2003_reset(FH_VOID)
{
    /* The power reset toggles GPIO 13, and it is done not by the sensor driver but by the board layer:
     * in the stock ipcam it is p_gpio_write(reset, 0) -> usleep(10000) -> p_gpio_write(1)
     * BEFORE API_ISP_SetSensorFmt, i.e. outside this method table. Here it is
     * a software reset: stop the stream so that the next table upload lands
     * on a stopped sensor. */
    (void)reg_write(REG_STREAM, 0x01);
}

int cv2003_stream_off(void)
{
    return reg_write(REG_STREAM, 0x01);
}

static FH_SINT32 cv2003_deinit(FH_VOID)
{
    (void)cv2003_stream_off();
    bus_close();
    st.mode = NULL;
    return 0;
}

/*
 * set_sns_fmt — select a mode and upload its table.
 *
 * format is a value of enum FORMAT (isp/isp_enum.h). Stock passes 0x203 (FORMAT_1080P25),
 * or 0x204 at 30 fps. Whatever is not in cv2003_modes is rejected with a clear message
 * rather than "setting up something similar": a silently delivered wrong mode takes hours to find.
 */
static FH_SINT32 cv2003_set_sns_fmt(int format)
{
    const struct cv2003_mode *m = NULL;
    for (unsigned i = 0; i < CV2003_NMODES; i++)
        if (cv2003_modes[i].format == (uint32_t)format) {
            m = &cv2003_modes[i];
            break;
        }

    if (!m) {
        fprintf(stderr, "cv2003: режим 0x%x не поддержан. Есть только:", (unsigned)format);
        for (unsigned i = 0; i < CV2003_NMODES; i++)
            fprintf(stderr, " %s(0x%x)", cv2003_modes[i].name, cv2003_modes[i].format);
        fprintf(stderr, "\n");
        return -1;
    }

    if (bus_open() != 0)
        return -1;

    if (regs_load(m->regs, m->nregs) != 0)
        return -1;

    /* Enable MIPI transmission — like the stock driver at the end of set_sns_fmt.
     * The pause is mandatory: the sensor needs time after the table upload, stock
     * uses exactly 10 ms. */
    usleep(10000);
    if (reg_write(REG_MIPI_EN, 0x01) != 0) {
        fprintf(stderr, "cv2003: не удалось разрешить передачу (0x%04x)\n",
                REG_MIPI_EN);
        return -1;
    }

    st.mode    = m;
    st.frame_h = m->vts;
    printf("cv2003: режим %s — %ux%u@%u, VTS=%u\n",
           m->name, m->width, m->height, m->fps, m->vts);
    return 0;
}

/* kick — start the stream: 0x3000 = 0 (this is how the mode tables end).
 *
 * For comparison: in the stock driver kick is an EMPTY STUB (`bx lr`), it does the whole
 * start in set_sns_fmt. We keep the write here because this way the stream can be
 * stopped and started again without re-uploading the table; MIPI enable
 * (0x3141) is already set in set_sns_fmt by then, as in stock. */
static FH_SINT32 cv2003_kick(FH_VOID)
{
    return reg_write(REG_STREAM, 0x00) == 0 ? 0 : -1;
}

static FH_SINT32 cv2003_set_sns_reg(FH_UINT16 addr, FH_UINT16 data)
{
    return reg_write(addr, (uint8_t)data) == 0 ? 0 : -1;
}

static FH_SINT32 cv2003_get_sns_reg(FH_UINT16 addr, FH_UINT16 *data)
{
    if (!data)
        return -1;
    uint8_t v = 0;
    if (reg_read(addr, &v) != 0)
        return -1;
    *data = v;
    return 0;
}

/* WDR (long and short frame) is not used with this sensor in stock: in enum FORMAT
 * its modes are ordinary ones, not FORMAT_WDR_*. The exposure ratio is kept at 1:1. */
static FH_SINT32 cv2003_set_exposure_ratio(FH_UINT32 exposure_ratio)
{
    (void)exposure_ratio;
    return 0;
}

static FH_SINT32 cv2003_get_exposure_ratio(FH_UINT32 *exposure_ratio)
{
    if (!exposure_ratio)
        return -1;
    *exposure_ratio = 64;   /* U.6: 0x40 == x1.0 */
    return 0;
}

/*
 * get_sensor_attribute — the ISP asks by name. The vendor documents the set of names nowhere,
 * so we answer what we can state reliably, and for an unknown one honestly return
 * an error: making up a number here means leading AE astray and then debugging it.
 * The names the ISP actually asks for will show up in the log through this same message.
 */
static FH_SINT32 cv2003_get_sensor_attribute(char *name, FH_UINT32 *value)
{
    if (!name || !value)
        return -1;

    const struct cv2003_mode *m = mode_current();

    if (strcmp(name, "fps") == 0)            { *value = m->fps;    return 0; }
    if (strcmp(name, "width") == 0)          { *value = m->width;  return 0; }
    if (strcmp(name, "height") == 0)         { *value = m->height; return 0; }
    if (strcmp(name, "vts") == 0)            { *value = m->vts;    return 0; }
    if (strcmp(name, "lane_num") == 0)       { *value = 1;         return 0; }
    if (strcmp(name, "sensor_i2c_addr") == 0){ *value = CV2003_I2C_ADDR; return 0; }

    fprintf(stderr, "cv2003: ISP спросил неизвестный атрибут \"%s\"\n", name);
    return -1;
}

/* How many MIPI lanes the ISP allowed. The board has one, so we only remember the value
 * and complain if the ISP has for some reason decided there are more. */
static FH_SINT32 cv2003_set_lane_num_max(FH_UINT32 lane_num_max)
{
    st.lane_max = lane_num_max;
    if (lane_num_max > 1)
        fprintf(stderr, "cv2003: ISP предлагает %u линий MIPI, на плате разведена одна\n",
                (unsigned)lane_num_max);
    return 0;
}

/* The sensor does not compute white balance itself — the ISP does. Return neutral
 * unity coefficients (U.6) and accept others', doing nothing. */
static FH_SINT32 cv2003_get_awb_gain(FH_UINT32 *awb_gain)
{
    if (!awb_gain)
        return -1;
    /* SENSOR_AWB_GAIN_SIZE == 12 bytes == three words: r, g, b */
    awb_gain[0] = awb_gain[1] = awb_gain[2] = 64;
    return 0;
}

static FH_SINT32 cv2003_set_awb_gain(FH_UINT32 *awb_gain)
{
    (void)awb_gain;
    return 0;
}

static FH_SINT32 cv2003_common_if(unsigned int cmd,
                                  ISP_SENSOR_COMMON_CMD_DATA0 *data0,
                                  ISP_SENSOR_COMMON_CMD_DATA1 *data1)
{
    (void)data0;
    (void)data1;
    /* We have nothing to add from enum COMMON_IF_CMD: CMD_INIT is done by init(), the rest
     * (map intt/gain, BLC, GPIO) the ISP takes from its own settings. Silently answer "ok"
     * to CMD_INIT and report everything else, to learn what it asks for at all. */
    if (cmd == CMD_INIT)
        return 0;
    fprintf(stderr, "cv2003: common_if(cmd=%u) не реализован\n", cmd);
    return -1;
}

/*
 * Auto exposure limits.
 *
 * minIntt = 1 line and maxAGain = 0x3ff7 are taken from the stock get_sns_ae_default (they are
 * constants there). The maximum exposure time is a frame with no margin for service lines:
 * the stock set_sns_intt clamps the result to [8, VTS_in_half_lines - 4], which in lines
 * corresponds to VTS - 2.
 */
static FH_SINT32 cv2003_get_sns_ae_default(Sensor_AE_Default_S *d)
{
    if (!d)
        return -1;

    const struct cv2003_mode *m = mode_current();

    d->minIntt     = 1;
    d->maxIntt     = m->vts > 2 ? (unsigned)(m->vts - 2) : 1;
    d->minAGain    = 64;        /* U.6: x1.0 */
    d->maxAGain    = 0x3ff7;    /* as in stock */
    d->fullLineStd = m->vts;
    d->MinRstLine  = 2;
    return 0;
}

static FH_SINT32 cv2003_get_sns_ae_info(Sensor_AE_INFO_S *info)
{
    if (!info)
        return -1;

    const struct cv2003_mode *m = mode_current();

    info->currIntt   = st.intt;
    info->currAGain  = st.again ? st.again : 64;
    info->currHsf    = m->hts;                               /* line period in clocks */
    info->currFrameH = st.frame_h ? st.frame_h : m->vts;
    return 0;
}

/*
 * Exposure time. The main subtlety of this sensor: the registers hold NOT the exposure time
 * but the rest of the frame — "how long to wait after exposure". The stock driver computes it as:
 *
 *     exp = VTS_in_half_lines - 2 * intt,   clamped to [8, VTS_in_half_lines - 4]
 *
 * and spreads it over three registers 0x304a/0x3049/0x3048 (high byte first).
 * Half-lines because the cv2003 frame counter counts in halves of lines (in the register
 * tables this is visible from VTS=1125 with "2250 half-lines").
 *
 * All three bytes must be written; we keep the stock high->low order, it is not
 * accidental: on such sensors the low byte usually latches the whole value.
 *
 * CHECKED ON A LIVE SENSOR, and this matters, because a third-party CV2003 driver for
 * Hisilicon (OpenIPC/openhisilicon#283) treats these registers DIRECTLY, without inversion.
 * After the stock 1080P25 table the sensor holds: 0x3020/21 = 2700, 0x3048..4a = 6.
 * Read directly, this would be an exposure of 6 lines out of 1350 — an almost black frame;
 * with inversion it comes out as (2700 - 6)/2 = 1347 lines, i.e. practically the full frame,
 * which makes sense for a startup state. So the inversion here is real. That driver
 * was never run on hardware ("Not yet run on a CV2003"), and issue #355 about it did in fact
 * complain of a very dim picture and later said "the inversion of the exposure registers
 * was fixed" — exactly the symptom the direct reading produces.
 * Conclusion: there is NO need to check this spot against that driver, ours is verified by experiment.
 */
static FH_SINT32 cv2003_set_sns_intt(FH_UINT32 intt, FH_UINT8 fNo)
{
    if (fNo != 0)
        return 0;          /* WDR is not used: there is only one frame */

    const unsigned half_lines = (st.frame_h ? st.frame_h : mode_current()->vts) * 2u;

    unsigned exp;
    if (2u * intt >= half_lines)
        exp = 8;                       /* exposure longer than the frame: hit the minimum remainder */
    else
        exp = half_lines - 2u * intt;

    if (exp < 8)
        exp = 8;
    if (half_lines > 4u && exp > half_lines - 4u)
        exp = half_lines - 4u;

    if (reg_write(REG_EXP_HI,  (uint8_t)((exp >> 16) & 0xff)) != 0 ||
        reg_write(REG_EXP_MID, (uint8_t)((exp >> 8)  & 0xff)) != 0 ||
        reg_write(REG_EXP_LO,  (uint8_t)( exp        & 0xff)) != 0)
        return -1;

    st.intt = intt;
    return 0;
}

/* Set the exposure time from outside, in lines.
 *
 * We have no auto exposure: after the stock 1080P25 table the sensor
 * holds exp = 6, i.e. the exposure time EQUALS almost the whole frame (1347 lines
 * out of 1350). In the dark this is unnoticeable, but in light it overexposes: the mean
 * brightness is 244 with a video range upper limit of 235.
 *
 * The register is inverted — it holds the REMAINDER of the frame, not the exposure time:
 * exp = VTS_half_lines - 2*intt. So a SMALLER intt gives a LARGER
 * value in the register and a shorter exposure. */
/* Exposure time from outside, on a live stream. Do NOT stop the stream: stock writes these
 * registers on the fly, and the sensor applies them itself (checked by writing to 0x3048..0x304a
 * and 0x3154: the brightness changes a frame or two later).
 * There used to be a stop-write-start here, based on an experiment made before frames were normal;
 * the stop cut a frame off in the middle, DRC statistics stayed incomplete, and at
 * every auto exposure step dark rectangles flashed in the frame. */
int cv2003_exposure_lines(unsigned lines)
{
    return cv2003_set_sns_intt(lines, 0) == 0 ? 0 : -1;
}

/* The same from outside: bit 0 — flip, bit 1 — mirror. */
int cv2003_flipmirror(unsigned bits)
{
    return cv2003_set_flipmirror(bits) == 0 ? 0 : -1;
}

/* The sensor takes only whole lines — drop the fraction rather than rounding up:
 * overexposing is worse than underexposing, AE will make it up with gain. */
static FH_SINT32 cv2003_calc_sns_valid_intt(FH_UINT32 *u32Intt)
{
    if (!u32Intt)
        return -1;

    const unsigned vts = st.frame_h ? st.frame_h : mode_current()->vts;
    if (*u32Intt < 1)
        *u32Intt = 1;
    if (vts > 2 && *u32Intt > vts - 2)
        *u32Intt = vts - 2;
    return 0;
}

/*
 * Gain. The stock driver splits it into two parts:
 *
 *   analog  — an index in the cv2003_again[] table (249 entries, U.6, x1.0..x32.0):
 *                the first i with tbl[i] <= gain < tbl[i+1] is taken and written to 0x3154;
 *   digital — gain >> 5, clamped to [0x40, 0x400], into the pair 0x314d/0x314c;
 *                if gain >> 5 falls short of 0x40, exactly 0x40 (x1.0) is set.
 *
 * Plus a range switch in 0x3804: 0x10 at gain <= 0x400, 0x15 at gain >= 0x800.
 * In the interval 0x400 < gain < 0x800 stock does not touch the register at all — we leave it as is,
 * this is hysteresis, not an omission in our implementation.
 *
 * The table is confirmed independently. The CV2003 driver for Hisilicon
 * (OpenIPC/openhisilicon#283) keeps no table but computes the gain with the formula
 * 256/(256 - c), where c is the code in register 0x3154. A comparison showed agreement with ALL
 * 249 entries of our table taken from the stock ipcam (discrepancies larger than
 * one rounding unit: none; the ends matched exactly: c=0 -> x1.0, c=248 -> x32.0).
 * That is, two independent sources describe the same sensor identically.
 * We keep the table: looking it up is more precise than inverting the formula and requires no
 * division in code that is called on every frame.
 */
static FH_SINT32 cv2003_set_sns_gain(FH_UINT32 again, FH_UINT8 fNo)
{
    if (fNo != 0)
        return 0;

    /* Analog gain index. The condition is exactly the stock one:
     *     tbl[i] <= again AND tbl[i+1] >= again
     * The second comparison is NON-STRICT, and this matters: the table has repeats
     * (0x40 appears four times in a row, and further on such groups of 2-4 entries
     * occur right to the end). With a strict `again < tbl[i+1]` the search
     * skips the whole group and returns the index of its end instead of its start: at
     * gain=64 stock picks 0, the strict variant picks 3. A check over the whole
     * working range 64..2048 gave 184 discrepancies out of 1985. */
    unsigned idx = CV2003_NAGAIN - 1;   /* above the whole table: the edge */
    for (unsigned i = 0; i + 1 < CV2003_NAGAIN; i++) {
        if (cv2003_again[i] <= again && cv2003_again[i + 1] >= again) {
            idx = i;
            break;
        }
    }

    /* digital gain */
    unsigned dgain = again >> 5;
    if (dgain <= 0x3f)
        dgain = 0x40;
    else if (dgain > 0x400)
        dgain = 0x400;

    if (again <= 0x400) {
        if (reg_write(REG_GAIN_RANGE, 0x10) != 0)
            return -1;
    } else if (again >= 0x800) {
        if (reg_write(REG_GAIN_RANGE, 0x15) != 0)
            return -1;
    }

    if (reg_write(REG_AGAIN_IDX, (uint8_t)idx) != 0 ||
        reg_write(REG_DGAIN_HI,  (uint8_t)((dgain >> 8) & 0xff)) != 0 ||
        reg_write(REG_DGAIN_LO,  (uint8_t)( dgain       & 0xff)) != 0)
        return -1;

    st.again = again;
    return 0;
}

static FH_SINT32 cv2003_calc_sns_valid_gain(FH_UINT32 *u32Gain)
{
    if (!u32Gain)
        return -1;
    if (*u32Gain < 64)
        *u32Gain = 64;                      /* the sensor can't go below x1.0 */
    if (*u32Gain > cv2003_again[CV2003_NAGAIN - 1])
        *u32Gain = cv2003_again[CV2003_NAGAIN - 1];
    return 0;
}

/*
 * Frame height — AE uses it to lengthen the exposure by lowering the frame rate ("slow shutter").
 * Registers 0x3021/0x3020 hold HALF-LINES, so the value is doubled, and only 7 bits
 * go into the upper register (stock does the same).
 *
 * Half-lines are confirmed by reading a live sensor: after the 1080P25 table, which has
 * VTS = 1350, the registers hold 2700 — exactly twice as much. (The Hisilicon driver
 * writes this field without doubling, but its constant is different too — 2400; the two don't
 * contradict each other, their VTS is just specified in half-lines from the start.)
 */
static FH_SINT32 cv2003_set_sns_frame_height(FH_UINT32 frameH)
{
    const unsigned half = frameH * 2u;

    if (reg_write(REG_FRAME_H_HI, (uint8_t)((half >> 8) & 0x7f)) != 0 ||
        reg_write(REG_FRAME_H_LO, (uint8_t)( half       & 0xff)) != 0)
        return -1;

    st.frame_h = frameH;
    return 0;
}

/*
 * Bayer pattern for the different combinations of mirror and flip.
 *
 * The element order is defined in isp_sensor_if.h: {normal, flip, mirror, flip+mirror}.
 * The stock table (0x5b8ff8). The array is static because the ISP stores the pointer rather than copying
 * MIRROR_FLIP_BAYER_FORMATE_SIZE bytes from the stack.
 */
static FH_UINT32 *cv2003_get_mirror_flip_bayer_format(void)
{
    static FH_UINT32 bayer[4] = { 0, 3, 1, 2 };
    return bayer;
}

/*
 * White balance presets for four colour temperatures and LTM curves.
 *
 * We have none of our own taken from this camera: in the stock ipcam they are in a binary
 * ISP profile (still to be extracted), and they can't be made up — this is exactly
 * the "colour of the camera". We return neutral ones: the picture will be dull but honest,
 * and that is certainly better than one tinted at random. The ISP still works: it has its own
 * AWB, these values are only a starting point.
 *
 * Sizes are from isp_sensor_if.h: USER_AWB_GAIN_SIZE 48 bytes (4 temperatures x 3 channels),
 * USER_LTM_CURVE_SIZE 512 bytes (one curve is 128 registers).
 */
static FH_UINT32 *cv2003_get_user_awb_gain(FH_UINT32 idx)
{
    static FH_UINT32 awb[4][3] = {
        { 64, 64, 64 }, { 64, 64, 64 }, { 64, 64, 64 }, { 64, 64, 64 },
    };
    if (idx > 3)
        idx = 0;
    return awb[idx];
}

static FH_UINT32 *cv2003_get_user_ltm_curve(FH_UINT32 idx)
{
    (void)idx;
    return NULL;    /* we have no curve of our own — let the ISP use the built-in one */
}

/* The sensor is soldered to the board; an "is it connected" check is only needed for RTT
 * with several sensors, but since the ISP may ask, we answer from the bus. */
static FH_SINT32 cv2003_is_sensor_connect(void)
{
    uint8_t hi = 0, lo = 0;
    if (reg_read(REG_CHIP_ID_HI, &hi) != 0 || reg_read(REG_CHIP_ID_LO, &lo) != 0)
        return 0;
    return (((unsigned)hi << 8) | lo) == 0x2004 ? 1 : 0;
}

/* --------------------------------------------------------------- the table itself */

/*
 * Initialisation by field names, not by order: on any mismatch with the header
 * the compiler will say so itself. The data field is left zero — in the stock driver
 * it is NULL too (checked in the image: offset +0x48 == 0).
 */
static struct isp_sensor_if cv2003_sensor_if = {
    .name                                = (FH_CHAR *)"cv2003_mipi",
    .get_vi_attr                         = cv2003_get_vi_attr,
    .set_flipmirror                      = cv2003_set_flipmirror,
    .get_flipmirror                      = cv2003_get_flipmirror,
    .set_iris                            = cv2003_set_iris,
    .init                                = cv2003_init,
    .reset                               = cv2003_reset,
    .deinit                              = cv2003_deinit,
    .set_sns_fmt                         = cv2003_set_sns_fmt,
    .kick                                = cv2003_kick,
    .set_sns_reg                         = cv2003_set_sns_reg,
    .set_exposure_ratio                  = cv2003_set_exposure_ratio,
    .get_exposure_ratio                  = cv2003_get_exposure_ratio,
    .get_sensor_attribute                = cv2003_get_sensor_attribute,
    .set_lane_num_max                    = cv2003_set_lane_num_max,
    .get_sns_reg                         = cv2003_get_sns_reg,
    .get_awb_gain                        = cv2003_get_awb_gain,
    .set_awb_gain                        = cv2003_set_awb_gain,
    .data                                = NULL,
    .common_if                           = cv2003_common_if,
    .get_sns_ae_default                  = cv2003_get_sns_ae_default,
    .get_sns_ae_info                     = cv2003_get_sns_ae_info,
    .set_sns_intt                        = cv2003_set_sns_intt,
    .calc_sns_valid_intt                 = cv2003_calc_sns_valid_intt,
    .set_sns_gain                        = cv2003_set_sns_gain,
    .calc_sns_valid_gain                 = cv2003_calc_sns_valid_gain,
    .set_sns_frame_height                = cv2003_set_sns_frame_height,
    .get_sensor_mirror_flip_bayer_format = cv2003_get_mirror_flip_bayer_format,
    .get_user_awb_gain                   = cv2003_get_user_awb_gain,
    .get_user_ltm_curve                  = cv2003_get_user_ltm_curve,
    .is_sensor_connect                   = cv2003_is_sensor_connect,
};

struct isp_sensor_if *Sensor_Create(void)
{
    return &cv2003_sensor_if;
}

FH_VOID Sensor_Destroy(struct isp_sensor_if *s_if)
{
    (void)s_if;
    (void)cv2003_deinit();
}

/* Gain from outside, in U.6 format (64 = x1.0, 2048 = x32.0). On a live stream, without
 * stopping it — see cv2003_exposure_lines. The write itself (table index + the MANDATORY
 * 0x3804 range switch) is done in cv2003_set_sns_gain. */
int cv2003_gain_u6(unsigned gain)
{
    return cv2003_set_sns_gain(gain, 0) == 0 ? 0 : -1;
}
