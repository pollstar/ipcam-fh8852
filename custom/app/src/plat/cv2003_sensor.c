/*
 * cv2003_sensor.c — драйвер сенсора CV2003 (MIPI, 1 lane) для ISP Fullhan.
 *
 * SDK сенсоров не содержит: libisp.so только объявляет isp_core_sensor_install, а сам
 * драйвер — таблица функций struct isp_sensor_if, которую приложение отдаёт в ISP через
 * API_ISP_SensorRegCb(). Весь файл — реализация этой таблицы.
 *
 * Откуда взяты числа. Не из догадок: структура стокового драйвера (cv2003_mipi_sensor_if,
 * 124 байта по адресу 0x5b923c в ipcam) разобрана по образу целиком, и она **слот в слот**
 * совпала с isp_sensor_if.h из openfullhan — 31 указатель, data = NULL. То есть заголовок
 * вендора описывает ровно ту сборку ISP, что стоит на этой камере.
 *
 * Регистровые таблицы и таблица усиления вынесены в текстовые файлы custom/sensor/ и превращаются
 * в заголовки генератором (custom/tools/gen_sensor_regs.py) — руками 208 пар чисел
 * не переписываем.
 *
 * Что сенсор умеет на самом деле: ТОЛЬКО 1080p. В стоковом ipcam есть ровно четыре таблицы
 * (Sensor_Cfg_CV2003_MIPI_1080P{15,20,25,30}), регистры размера в них дают 1920x1080, и
 * статические ISP_VI_ATTR_S тоже 1920x1080. Стоковые venc_width0=2560x1440 получаются
 * апскейлом в VPSS (канал 2 настраивается на 2560x1440 при ISP 1920x1080) — то есть «4 МП»
 * этой камеры интерполированные. Знать это важно: гнаться за 1440p на входе бессмысленно.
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

/* Шина и адрес — подтверждены на живой камере: по этому адресу читается Chip ID. */
#define CV2003_I2C_BUS   "/dev/i2c-0"
#define CV2003_I2C_ADDR  0x35

/* Chip ID. Пара 0x3003/0x3002 даёт 0x2004 — это «настоящий» идентификатор модели:
 * его же проверяет сторонний драйвер CV2003 для Hisilicon (OpenIPC/openhisilicon#283),
 * и на нашем сенсоре он читается ровно таким. Пара 0x307a/0x3138 (0x02/0x03) — то, что
 * проверял стоковый ipcam; оставлена как вторая проверка, потому что проверена на живом
 * железе и различает ревизии. Сходятся обе — значит это точно CV2003. */
#define REG_CHIP_ID_HI   0x3003   /* 0x20 */
#define REG_CHIP_ID_LO   0x3002   /* 0x04 */
#define REG_CHIP_ID_A    0x307a   /* 0x02 либо 0x20 */
#define REG_CHIP_ID_B    0x3138   /* 0x03 */

/* Регистры, которыми ISP правит картинку в каждом кадре. Сняты из стокового драйвера:
 * это буквально те адреса, в которые пишут его set_sns_intt / set_sns_gain /
 * set_sns_frame_height (см. doc/fullhan-api.md → «Драйвер сенсора cv2003»). */
#define REG_EXP_HI       0x304a   /* выдержка, биты 23..16 */
#define REG_EXP_MID      0x3049   /* биты 15..8  */
#define REG_EXP_LO       0x3048   /* биты 7..0   */
#define REG_FRAME_H_HI   0x3021   /* высота кадра (полустроки), старшие 7 бит */
#define REG_FRAME_H_LO   0x3020   /* младшие 8 бит */
#define REG_AGAIN_IDX    0x3154   /* индекс в таблице аналогового усиления */
#define REG_DGAIN_HI     0x314d   /* цифровое усиление, старший байт */
#define REG_DGAIN_LO     0x314c   /* младший байт */
#define REG_GAIN_RANGE   0x3804   /* переключение диапазона усиления: 0x10 / 0x15 */
#define REG_MIRROR_FLIP  0x3007   /* зеркало/переворот */
#define REG_STREAM       0x3000   /* 0 — поток идёт (так в таблицах), 1 — стоп */
/* Разрешение передачи по MIPI. Стоковый драйвер пишет сюда 1 в КОНЦЕ set_sns_fmt,
 * после паузы 10 мс, и только после этого сенсор начинает отдавать кадры — см.
 * его код по адресу 0x386810: usleep(10000); Sensor_Write(0x3141, 1).
 * Одного 0x3000=0 недостаточно: с ним регистры отвечают, но приёмник MIPI
 * не видит ни одного кадра (проверено на живой камере). */
#define REG_MIPI_EN      0x3141

/* Текущее состояние. Драйвер ISP однопоточный по отношению к этим вызовам (зовёт их
 * из своего потока обработки кадра), поэтому блокировок здесь нет — как и в стоковом. */
static struct {
    int                        fd;        /* дескриптор шины I2C, -1 если закрыта */
    const struct cv2003_mode  *mode;      /* выбранный режим, NULL до set_sns_fmt */
    unsigned                   frame_h;   /* текущая высота кадра в строках */
    unsigned                   intt;      /* последняя выставленная выдержка, строк */
    unsigned                   again;     /* последнее усиление, U.6 */
    unsigned                   flipmirror;/* бит0 flip, бит1 mirror */
    unsigned                   lane_max;  /* сколько линий MIPI разрешил ISP */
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
    /* Адрес задаём в каждом сообщении I2C_RDWR, но I2C_SLAVE всё равно выставляем:
     * иначе ядро может отдать шину другому владельцу. */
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

/* Адрес регистра 16 бит, значение 8 бит — порядок старший байт первым. */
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

/* Залить таблицу режима. Ошибку возвращаем на первой же неудачной записи: продолжать
 * заливку по мёртвой шине смысла нет, а сенсор в полунастроенном виде только путает. */
static int regs_load(const struct cv2003_reg *regs, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        if (reg_write(regs[i].addr, regs[i].val) != 0) {
            fprintf(stderr, "cv2003: таблица оборвалась на записи %u из %u\n", i, n);
            return -1;
        }
    return 0;
}

/* --------------------------------------------------------- методы isp_sensor_if */

/* Режим по умолчанию до set_sns_fmt: 25 к/с, как у стока (он зовёт SetSensorFmt(0x203)). */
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
 * get_vi_attr — какой кадр сенсор отдаёт ISP.
 *
 * Значения не выдуманы: это ровно те статические ISP_VI_ATTR_S, что лежат в стоковом
 * ipcam (@0x5b8f48..0x5b8f90) и на которые ссылается его таблица режимов. Разобраны
 * по образу пословно, сведены в custom/sensor/cv2003_regs.txt.
 *
 * Про u16WndWidth: вопреки имени это НЕ ширина, а период строки в тактах (5000/3000/
 * 2500/5141 по режимам, при неизменных 1920 в u16PicWidth). Путать с шириной нельзя.
 */
static FH_SINT32 cv2003_get_vi_attr(ISP_VI_ATTR_S *vi_attr)
{
    if (!vi_attr)
        return -1;

    const struct cv2003_mode *m = mode_current();

    memset(vi_attr, 0, sizeof *vi_attr);
    vi_attr->u16WndHeight   = m->vts;    /* строк в кадре */
    vi_attr->u16WndWidth    = m->hts;    /* период строки в тактах, не ширина */
    vi_attr->u16InputHeight = m->height;
    vi_attr->u16InputWidth  = m->width;
    vi_attr->u16OffsetX     = 0;
    vi_attr->u16OffsetY     = 0;
    vi_attr->u16PicHeight   = m->height;
    vi_attr->u16PicWidth    = m->width;
    vi_attr->u16FrameRate   = m->fps;
    vi_attr->enBayerType    = (ISP_BAYER_TYPE)0;   /* у всех четырёх режимов 0 */
    return 0;
}

/*
 * Зеркало и переворот. Бит 0 — flip (вертикаль), бит 1 — mirror (горизонталь):
 * так написано в isp_sensor_if.h, и этому отвечает стоковая пара img_mirror=1,
 * img_flip=1, то есть значение 3.
 *
 * Регистр один, биты в нём идут в том же порядке, что и в аргументе, поэтому
 * перекладывать нечего — но маской ограничиваем, чтобы чужие биты не затереть.
 */
static FH_SINT32 cv2003_set_flipmirror(FH_UINT32 sensor_en_stat)
{
    uint8_t cur = 0;
    if (reg_read(REG_MIRROR_FLIP, &cur) != 0)
        return -1;

    uint8_t next = (uint8_t)((cur & ~0x03u) | (sensor_en_stat & 0x03u));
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

/* Диафрагмы у этой камеры нет — объектив с фиксированным отверстием. Метод обязан
 * существовать (ISP зовёт его не проверяя), поэтому он есть и честно ничего не делает. */
static FH_SINT32 cv2003_set_iris(FH_UINT32 iris)
{
    (void)iris;
    return 0;
}

/* init — только открыть шину и убедиться, что сенсор отвечает. Регистры заливает
 * set_sns_fmt: так же разделено и в стоковом драйвере. */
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
    /* Сброс по питанию дёргает GPIO 13, и делает это не драйвер сенсора, а слой платы:
     * в стоковом ipcam это p_gpio_write(reset, 0) -> usleep(10000) -> p_gpio_write(1)
     * ПЕРЕД API_ISP_SetSensorFmt, то есть снаружи этой таблицы методов. Здесь же —
     * программный сброс: останавливаем поток, чтобы следующая заливка таблицы легла
     * на остановленный сенсор. */
    (void)reg_write(REG_STREAM, 0x01);
}

static FH_SINT32 cv2003_deinit(FH_VOID)
{
    (void)reg_write(REG_STREAM, 0x01);
    bus_close();
    st.mode = NULL;
    return 0;
}

/*
 * set_sns_fmt — выбрать режим и залить его таблицу.
 *
 * format — значение enum FORMAT (isp/isp_enum.h). Сток зовёт 0x203 (FORMAT_1080P25),
 * либо 0x204 при 30 к/с. Чего нет в cv2003_modes — то отвергаем с внятным сообщением,
 * а не «настраиваем похожее»: молча отданный не тот режим потом ищется часами.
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

    /* Разрешить передачу по MIPI — как стоковый драйвер в конце set_sns_fmt.
     * Пауза обязательна: сенсору нужно время после заливки таблицы, у стока
     * ровно 10 мс. */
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

/* kick — пустить поток: 0x3000 = 0 (так заканчиваются таблицы режимов).
 *
 * Для сравнения: у стокового драйвера kick — ПУСТАЯ ЗАГЛУШКА (`bx lr`), весь пуск
 * он делает в set_sns_fmt. Мы оставляем запись здесь, потому что так поток можно
 * останавливать и пускать повторно, не перезаливая таблицу; разрешение MIPI
 * (0x3141) при этом уже выставлено в set_sns_fmt, как у стока. */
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

/* WDR (длинный и короткий кадр) этим сенсором в стоке не используется: в enum FORMAT
 * его режимы — обычные, не FORMAT_WDR_*. Отношение экспозиций держим как 1:1. */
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
 * get_sensor_attribute — ISP спрашивает по имени. Набор имён вендор нигде не документирует,
 * поэтому отвечаем на то, что можем сказать достоверно, а на незнакомое честно возвращаем
 * ошибку: выдумать число здесь — значит увести AE в сторону и потом это отлаживать.
 * Имена, которые реально спросит ISP, увидим в логе по этому же сообщению.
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

/* Сколько линий MIPI разрешил ISP. У платы одна, так что значение только запоминаем
 * и жалуемся, если ISP почему-то решил, что их больше. */
static FH_SINT32 cv2003_set_lane_num_max(FH_UINT32 lane_num_max)
{
    st.lane_max = lane_num_max;
    if (lane_num_max > 1)
        fprintf(stderr, "cv2003: ISP предлагает %u линий MIPI, на плате разведена одна\n",
                (unsigned)lane_num_max);
    return 0;
}

/* Баланс белого сенсор сам не считает — им занимается ISP. Возвращаем нейтральные
 * единичные коэффициенты (U.6) и принимаем чужие, ничего не делая. */
static FH_SINT32 cv2003_get_awb_gain(FH_UINT32 *awb_gain)
{
    if (!awb_gain)
        return -1;
    /* SENSOR_AWB_GAIN_SIZE == 12 байт == три слова: r, g, b */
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
    /* Из enum COMMON_IF_CMD нам нечего добавить: CMD_INIT делает init(), остальное
     * (map intt/gain, BLC, GPIO) ISP берёт из своих настроек. Молча отвечаем «ок»
     * на CMD_INIT и сообщаем про всё прочее, чтобы знать, что он вообще спрашивает. */
    if (cmd == CMD_INIT)
        return 0;
    fprintf(stderr, "cv2003: common_if(cmd=%u) не реализован\n", cmd);
    return -1;
}

/*
 * Пределы автоэкспозиции.
 *
 * minIntt = 1 строка и maxAGain = 0x3ff7 взяты из стокового get_sns_ae_default (там они
 * стоят константами). Максимальная выдержка — кадр без запаса на служебные строки:
 * стоковый set_sns_intt зажимает результат в [8, VTS_полустрок - 4], что в строках
 * соответствует VTS - 2.
 */
static FH_SINT32 cv2003_get_sns_ae_default(Sensor_AE_Default_S *d)
{
    if (!d)
        return -1;

    const struct cv2003_mode *m = mode_current();

    d->minIntt     = 1;
    d->maxIntt     = m->vts > 2 ? (unsigned)(m->vts - 2) : 1;
    d->minAGain    = 64;        /* U.6: x1.0 */
    d->maxAGain    = 0x3ff7;    /* как в стоке */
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
    info->currHsf    = m->hts;                               /* период строки в тактах */
    info->currFrameH = st.frame_h ? st.frame_h : m->vts;
    return 0;
}

/*
 * Выдержка. Главная тонкость этого сенсора: в регистрах лежит НЕ время экспозиции,
 * а остаток кадра — «сколько ждать после экспозиции». Стоковый драйвер считает так:
 *
 *     exp = VTS_в_полустроках - 2 * intt,   зажатый в [8, VTS_в_полустроках - 4]
 *
 * и раскладывает по трём регистрам 0x304a/0x3049/0x3048 (старший байт первым).
 * Полустроки — потому что счётчик кадра у cv2003 ведётся в половинах строк (в таблицах
 * регистров это видно по VTS=1125 при «полустроки 2250»).
 *
 * Записать нужно все три байта; порядок старший->младший сохраняем стоковый, он не
 * случаен: младший байт у таких сенсоров обычно защёлкивает значение целиком.
 *
 * ПРОВЕРЕНО НА ЖИВОМ СЕНСОРЕ, и это важно, потому что сторонний драйвер CV2003 для
 * Hisilicon (OpenIPC/openhisilicon#283) трактует эти регистры ПРЯМО, без инверсии.
 * После стоковой таблицы 1080P25 в сенсоре стоит: 0x3020/21 = 2700, 0x3048..4a = 6.
 * При прямой трактовке это была бы выдержка 6 строк из 1350 — кадр почти чёрный;
 * при инверсии получается (2700 - 6)/2 = 1347 строк, то есть практически полный кадр,
 * что для стартового состояния и логично. Так что инверсия здесь настоящая. Тот драйвер
 * на железе не запускали («Not yet run on a CV2003»), а в issue #355 по нему как раз
 * жаловались на очень тусклую картинку и потом «инверсию регистров экспозиции
 * исправляли» — ровно тот симптом, который даёт прямая трактовка.
 * Вывод: по этому месту сверяться с тем драйвером НЕ нужно, у нас проверено опытом.
 */
static FH_SINT32 cv2003_set_sns_intt(FH_UINT32 intt, FH_UINT8 fNo)
{
    if (fNo != 0)
        return 0;          /* WDR не используется: кадр только один */

    const unsigned half_lines = (st.frame_h ? st.frame_h : mode_current()->vts) * 2u;

    unsigned exp;
    if (2u * intt >= half_lines)
        exp = 8;                       /* выдержка больше кадра: упираемся в минимум остатка */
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

/* Задать выдержку снаружи, в строках.
 *
 * Автоэкспозиции у нас нет: после стоковой таблицы 1080P25 в сенсоре
 * стоит exp = 6, то есть выдержка РАВНА почти всему кадру (1347 строк
 * из 1350). В темноте это незаметно, а при свете даёт пересвет: средняя
 * яркость 244 при верхнем пределе видеодиапазона 235.
 *
 * Регистр инвертирован — в нём лежит ОСТАТОК кадра, а не выдержка:
 * exp = VTS_полустрок - 2*intt. Поэтому МЕНЬШЕЕ intt даёт БОЛЬШЕЕ
 * значение в регистре и более короткую экспозицию. */
/* Выдержка снаружи. Регистры 0x3048..0x304a сенсор принимает всегда — они
 * читаются назад сразу, — но на КАДР новое значение не действует, пока поток
 * не перезапущен. Проверено прямым опытом: без перезапуска изменение
 * экспозиции в 130 раз не сдвинуло яркость ни на единицу (228.8 до и после,
 * четыре замера); с перезапуском та же запись дала 243.3 -> 228.5.
 *
 * Поэтому здесь обязательна последовательность стоп-запись-пуск. Она же
 * нужна и при вызове до isp_sensor_up: тот заканчивается командой пуска,
 * так что поток к этому моменту уже идёт в любом случае. */
int cv2003_exposure_lines(unsigned lines)
{
    int rc;

    (void)reg_write(REG_STREAM, 0x01);      /* стоп */
    rc = cv2003_set_sns_intt(lines, 0) == 0 ? 0 : -1;
    if (reg_write(REG_STREAM, 0x00) != 0)   /* пуск */
        return -1;
    return rc;
}

/* Зеркало и переворот снаружи: бит 0 — flip (вертикаль), бит 1 — mirror
 * (горизонталь). Сток держит 3, мы по умолчанию не трогаем регистр вовсе.
 *
 * ВАЖНО, чтобы не искать тут лишнего: на этой камере сам сенсор стоит
 * НА БОКУ, то есть кадр повёрнут на 90 градусов. Поворот этими битами
 * не задаётся — они дают только отражения по осям. Зеркальный текст на
 * пробном снимке объяснялся именно разворотом сенсора, а не нулём в
 * регистре. Нужное значение зависит от того, как камера закреплена, и
 * подбирается при установке; поворот, если понадобится, делается не
 * здесь, а в VPSS (поле Rotate в /proc/driver/vpu). */
int cv2003_flipmirror(unsigned bits)
{
    return cv2003_set_flipmirror(bits) == 0 ? 0 : -1;
}

/* Сенсор берёт только целые строки — дробную часть отбрасываем, а не округляем вверх:
 * переэкспонировать хуже, чем недоэкспонировать, AE доберёт усилением. */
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
 * Усиление. Стоковый драйвер делит его на две части:
 *
 *   аналоговая — индекс в таблице cv2003_again[] (249 записей, U.6, x1.0..x32.0):
 *                берётся первый i, для которого tbl[i] <= gain < tbl[i+1], и пишется в 0x3154;
 *   цифровая   — gain >> 5, зажатая в [0x40, 0x400], в пару 0x314d/0x314c;
 *                если gain >> 5 не дотягивает до 0x40, ставится ровно 0x40 (x1.0).
 *
 * Плюс переключение диапазона в 0x3804: 0x10 при gain <= 0x400, 0x15 при gain >= 0x800.
 * В промежутке 0x400 < gain < 0x800 сток не трогает регистр вовсе — оставляем как есть,
 * это гистерезис, а не пропуск в нашей реализации.
 *
 * Таблица подтверждена независимо. Драйвер CV2003 для Hisilicon
 * (OpenIPC/openhisilicon#283) таблицы не держит, а считает усиление по формуле
 * 256/(256 - c), где c — код в регистре 0x3154. Сверка показала совпадение со ВСЕМИ
 * 249 записями нашей таблицы, снятой из стокового ipcam (расхождений больше чем на
 * единицу округления — ноль; края сошлись точно: c=0 -> x1.0, c=248 -> x32.0).
 * То есть два независимых источника описывают один и тот же сенсор одинаково.
 * Таблицу оставляем: поиск по ней точнее обратного пересчёта формулы и не требует
 * деления в коде, который зовётся на каждый кадр.
 */
static FH_SINT32 cv2003_set_sns_gain(FH_UINT32 again, FH_UINT8 fNo)
{
    if (fNo != 0)
        return 0;

    /* Индекс аналогового усиления. Условие ровно стоковое:
     *     tbl[i] <= again И tbl[i+1] >= again
     * Второе сравнение НЕСТРОГОЕ, и это важно: в таблице есть повторы
     * (0x40 идёт четыре раза подряд, дальше такие группы по 2-4 записи
     * встречаются до самого конца). Со строгим `again < tbl[i+1]` поиск
     * проскакивает всю группу и даёт индекс её конца вместо начала: при
     * gain=64 сток выбирает 0, а строгий вариант — 3. Сверка по всему
     * рабочему диапазону 64..2048 дала 184 расхождения из 1985. */
    unsigned idx = CV2003_NAGAIN - 1;   /* выше всей таблицы: край */
    for (unsigned i = 0; i + 1 < CV2003_NAGAIN; i++) {
        if (cv2003_again[i] <= again && cv2003_again[i + 1] >= again) {
            idx = i;
            break;
        }
    }

    /* цифровое усиление */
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
        *u32Gain = 64;                      /* ниже x1.0 сенсор не умеет */
    if (*u32Gain > cv2003_again[CV2003_NAGAIN - 1])
        *u32Gain = cv2003_again[CV2003_NAGAIN - 1];
    return 0;
}

/*
 * Высота кадра — ею AE удлиняет выдержку, снижая частоту кадров («медленный затвор»).
 * Регистры 0x3021/0x3020 хранят ПОЛУСТРОКИ, поэтому значение удваивается, а в старший
 * регистр уходит только 7 бит (так делает и сток).
 *
 * Полустроки подтверждены чтением живого сенсора: после таблицы 1080P25, у которой
 * VTS = 1350, в регистрах стоит 2700 — ровно вдвое больше. (Драйвер для Hisilicon
 * пишет это поле без удвоения, но там и константа своя — 2400; одно другому не
 * противоречит, просто у них VTS сразу задан в полустроках.)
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
 * Bayer-паттерн при разных сочетаниях зеркала и переворота.
 *
 * Порядок элементов задан в isp_sensor_if.h: {обычный, flip, mirror, flip+mirror}.
 * У всех четырёх режимов стокового ipcam enBayerType = 0, и менять его при отражениях
 * этот сенсор не требует (строки/столбцы отражаются вместе с паттерном внутри самого
 * сенсора). Поэтому все четыре значения — нули; массив статический, потому что ISP
 * сохраняет указатель, а не копирует MIRROR_FLIP_BAYER_FORMATE_SIZE байт из стека.
 */
static FH_UINT32 *cv2003_get_mirror_flip_bayer_format(void)
{
    static FH_UINT32 bayer[4] = { 0, 0, 0, 0 };
    return bayer;
}

/*
 * Пресеты баланса белого по четырём цветовым температурам и кривые LTM.
 *
 * Своих, снятых с этой камеры, у нас нет: в стоковом ipcam они лежат в бинарном
 * ISP-профиле (его ещё предстоит вытащить), а выдумать их нельзя — это и есть
 * «цвет камеры». Отдаём нейтральные единицы: картинка будет блёклой, но честной,
 * и это заведомо лучше, чем окрашенная наугад. ISP при этом работает: AWB у него
 * свой, эти значения — только стартовая точка.
 *
 * Размеры — из isp_sensor_if.h: USER_AWB_GAIN_SIZE 48 байт (4 температуры x 3 канала),
 * USER_LTM_CURVE_SIZE 512 байт (одна кривая — 128 регистров).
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
    return NULL;    /* своей кривой нет — пусть ISP берёт встроенную */
}

/* Сенсор на плате распаян намертво; проверка «подключён ли» нужна только для RTT
 * с несколькими сенсорами, но раз уж ISP может спросить — отвечаем по шине. */
static FH_SINT32 cv2003_is_sensor_connect(void)
{
    uint8_t hi = 0, lo = 0;
    if (reg_read(REG_CHIP_ID_HI, &hi) != 0 || reg_read(REG_CHIP_ID_LO, &lo) != 0)
        return 0;
    return (((unsigned)hi << 8) | lo) == 0x2004 ? 1 : 0;
}

/* --------------------------------------------------------------- сама таблица */

/*
 * Инициализация по именам полей, а не по порядку: при любом расхождении с заголовком
 * компилятор скажет об этом сам. Поле data оставлено нулевым — в стоковом драйвере
 * оно тоже NULL (проверено по образу: смещение +0x48 == 0).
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

/* Усиление снаружи, в формате U.6 (64 = x1.0, 2048 = x32.0).
 *
 * Перезапуск потока нужен по той же причине, что и для выдержки: регистры
 * сенсор принимает сразу и отдаёт назад при чтении, но на кадр они не
 * действуют, пока поток идёт. Без него смена усиления выглядит как полное
 * отсутствие отклика — ровно так я и ошибся однажды.
 *
 * Сама запись (индекс таблицы + ОБЯЗАТЕЛЬНОЕ переключение диапазона 0x3804)
 * делается в cv2003_set_sns_gain. */
int cv2003_gain_u6(unsigned gain)
{
    int rc;

    (void)reg_write(REG_STREAM, 0x01);      /* стоп */
    rc = cv2003_set_sns_gain(gain, 0) == 0 ? 0 : -1;
    if (reg_write(REG_STREAM, 0x00) != 0)   /* пуск */
        return -1;
    return rc;
}
