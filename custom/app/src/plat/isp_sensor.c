/*
 * isp_sensor.c — joining the sensor driver with our own ISP, without libisp/libispcore.
 *
 * Why a separate file
 * --------------------
 * isp_core.c configures the ISP registers (see its header). But that alone won't produce frames:
 * a sensor is also needed, and the vendor brings it up with API_ISP_SensorInit / SetSensorFmt /
 * SensorKick, i.e. exactly the library we have moved away from. Here these steps
 * are performed directly: the sensor driver is a struct isp_sensor_if table
 * (cv2003_sensor.c, Sensor_Create), and its hooks can be called by ourselves.
 *
 * What exactly the vendor glue does was found out from stock, not guessed
 * (ipcam V1.1.1 17.0.x, symbols intact):
 *
 *   API_ISP_SensorInit   -> sensor->init()
 *   API_ISP_SetSensorFmt -> sensor->set_sns_fmt(format)
 *   API_ISP_Init         -> get_vi_attr, isp_core_set_mode(h), isp_core_init(attr,w,h)
 *   API_ISP_SensorKick   -> sensor->kick()
 *
 * The order is from the stock _media_driver_config (0x30d99c) and isp_core_resume (0x354e30).
 *
 * What is NOT here and why
 * ----------------------
 * We don't touch the VI registers (0x1a4/0x1a8/0x1ac/0x1b0). This is checked, not
 * assumed: in the whole stock binary exactly one function writes them,
 * isp_core_set_vi_gen_cfg, and NOBODY CALLS IT — the only path to it,
 * API_ISP_SetViGenCfg, is not called anywhere. So stock gets frames without ever
 * writing them: data reception from MIPI is brought up by the isp.ko driver itself. Writing them
 * "just in case" would be a divergence from stock in the most sensitive place.
 *
 * On the other hand ioctl 0x6919 is mandatory between register configuration and pipeline start:
 * in isp_core_resume it stands exactly there, and in our isp.ko it is handled as the same
 * bare code without movt (the driver zeroes 180 bytes of its state from +0x284 and
 * raises two flags). Without it statistics and frame reception are not enabled.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "isp/isp_sensor_if.h"
#include "isp_core.h"
#include "isp_sensor.h"

/* Sensor reset: GPIO 13, the name as in the stock ipcam — /sys/class/gpio/GPIO<N>/value
 * (GPIO in capitals, not gpio). Stock order: 0, 10 ms pause, 1. */
#define SENSOR_RESET_GPIO 13

/* Mode format for set_sns_fmt: 0x0203 is FORMAT_1080P25, the same value
 * the stock ipcam passes to API_ISP_SetSensorFmt for our sensor_id. */
#define SENSOR_FMT_1080P25 0x0203

/* ioctl with which stock arms VI and statistics before Isp_PkgEnable.
 * A bare command without a size: in stock `movw r1,#0x6919` and no movt. */
#define ISP_IOC_ARM_VI 0x6919

/* ISP start in the driver. The stock isp_core_init (0x355f0c) sends it FIRST,
 * even before mapping the registers: in the driver the command leads to isp_start
 * (isp_ioctl 0x4ea0). A bare command without a size — movw r1,#0x690a and no
 * movt, as with 0x6919. Without it the ISP in the driver is not started, however many registers
 * you write. */
#define ISP_IOC_START 0x690au

/* The MIPI lane limit the ISP announces to the sensor. The value is from stock:
 * isp_core_set_mipi_lane_num_to_sensor calls the hook with r0 = 2. */
#define ISP_MIPI_LANE_MAX 2

static struct isp_sensor_if *sns;

/* ----------------------------------------------------------------------- GPIO */

static int gpio_set(int gpio, int value)
{
	char path[64];
	snprintf(path, sizeof path, "/sys/class/gpio/GPIO%d/value", gpio);

	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return -1;

	int rc = write(fd, value ? "1" : "0", 1) == 1 ? 0 : -1;
	close(fd);
	return rc;
}

/* An unavailable GPIO is no reason to stop: on some boards it is not exported,
 * and the sensor is already out of reset anyway. But we must not stay silent, or "no frames" will
 * look like a mystery. */
static void sensor_reset(void)
{
	if (gpio_set(SENSOR_RESET_GPIO, 0) != 0) {
		printf("сенсор: GPIO %d недоступен, сброса не будет\n"
		       "        экспортировать: echo %d > /sys/class/gpio/export\n",
		       SENSOR_RESET_GPIO, SENSOR_RESET_GPIO);
		return;
	}
	usleep(10000);
	if (gpio_set(SENSOR_RESET_GPIO, 1) != 0)
		printf("сенсор: ОШИБКА, GPIO %d не вернулся в 1 — сенсор остался в сбросе\n",
		       SENSOR_RESET_GPIO);
}

/* ------------------------------------------------------------------ the bring-up itself */

int isp_sensor_up(uint32_t *width, uint32_t *height)
{
	sns = Sensor_Create();
	if (!sns) {
		fprintf(stderr, "сенсор: Sensor_Create вернул NULL\n");
		return -1;
	}
	printf("сенсор: драйвер \"%s\"\n", sns->name ? (char *)sns->name : "?");

	/* The sensor is soldered to the board, but it is worth asking: this also checks
	 * that the I2C bus is alive and the address is right, before any configuration. */
	if (sns->is_sensor_connect && sns->is_sensor_connect() != 1) {
		fprintf(stderr, "сенсор: не отвечает по I2C (Chip ID не сошёлся)\n");
		return -1;
	}

	/* We take the resolution from the driver itself rather than hardcoding it: get_vi_attr is what
	 * API_ISP_Init reads in stock before isp_core_init. */
	ISP_VI_ATTR_S attr;
	memset(&attr, 0, sizeof attr);
	if (!sns->get_vi_attr || sns->get_vi_attr(&attr) != 0) {
		fprintf(stderr, "сенсор: get_vi_attr не отдал параметры\n");
		return -1;
	}
	/* We take the processed size (u16PicWidth/Height), not the window one:
	 * the stock API_ISP_Init reads offsets +28/+30 from the structure, and in
	 * ISP_VI_ATTR_S these are exactly u16PicHeight and u16PicWidth. */
	printf("сенсор: окно %ux%u, вход %ux%u, картинка %ux%u, %u к/с\n",
	       attr.u16WndWidth, attr.u16WndHeight,
	       attr.u16InputWidth, attr.u16InputHeight,
	       attr.u16PicWidth, attr.u16PicHeight, attr.u16FrameRate);
	if (!attr.u16PicWidth || !attr.u16PicHeight) {
		fprintf(stderr, "сенсор: get_vi_attr вернул нулевой размер картинки\n");
		return -1;
	}
	*width = attr.u16PicWidth;
	*height = attr.u16PicHeight;

	/* How many MIPI lanes the ISP allows — the sensor has to be TOLD, and before init.
	 * The stock API_ISP_SensorInit (0x3445e0) consists of exactly two calls:
	 *   isp_core_set_mipi_lane_num_to_sensor()   -> sns->set_lane_num_max(2)
	 *   isp_core_init_sensor()                   -> sns->init()
	 * I used to skip the first of them. The two is hardwired into stock
	 * (mov r0, #2 at 0x354c18), it is the ISP limit and not the sensor's wish: cv2003
	 * will answer with its one via get_sns_reg_info("lane_num"). */
	if (sns->set_lane_num_max) {
		if (sns->set_lane_num_max(ISP_MIPI_LANE_MAX) != 0) {
			fprintf(stderr, "сенсор: set_lane_num_max(%u) не прошёл\n",
				ISP_MIPI_LANE_MAX);
			return -1;
		}
		printf("сенсор: предел линий MIPI объявлен (%u)\n",
		       ISP_MIPI_LANE_MAX);
	}

	if (sns->init && sns->init() != 0) {
		fprintf(stderr, "сенсор: init не прошёл\n");
		return -1;
	}

	/* Stock order: the GPIO reset stands BETWEEN init and set_sns_fmt. */
	sensor_reset();

	if (sns->set_sns_fmt && sns->set_sns_fmt(SENSOR_FMT_1080P25) != 0) {
		fprintf(stderr, "сенсор: set_sns_fmt(0x%04x) не прошёл\n",
			SENSOR_FMT_1080P25);
		return -1;
	}
	printf("сенсор: режим 0x%04x задан\n", SENSOR_FMT_1080P25);
	return 0;
}

/* The get_sensor_attribute hook of the sensor driver — the ISP needs it to ask for
 * VI polarities (the stock vi_pol). NULL if the sensor is not up or has no hook. */
int (*isp_sensor_attr_hook(void))(char *name, uint32_t *value)
{
	if (!sns || !sns->get_sensor_attribute)
		return NULL;
	/* The signature in the SDK is declared with FH_UINT32, which is the same uint32_t. */
	return (int (*)(char *, uint32_t *))sns->get_sensor_attribute;
}

/* MIPI receiver configuration — the stock mipi_init (0x3873a0).
 *
 * This is exactly what was missing: the receiver is configured by the DRIVER on a command,
 * there are no MIPI registers in the address space at all (a live stock has exactly one
 * /dev/mem mapping at 0xe8400000, like us).
 *
 * Stock opens /dev/isp with a SEPARATE descriptor, sends two commands and closes
 * it — hence the second /dev/isp fd visible in /proc/PID/fd of a live stock.
 * We repeat it exactly: another descriptor might be in a different state.
 *
 * Stock spreads six configuration words over two byte buffers:
 *   cfg[0]    -> second command, byte [1]
 *   cfg[1]    -> first: bit 0 into byte [1], bit 1 into byte [2]
 *   cfg[2..4] -> first, bytes [3], [4], [5]
 *   cfg[5]    -> second, byte [2]
 * Stock does not fill byte [0] of either buffer (there is stack garbage), and both commands
 * are declared _IOR, i.e. the driver apparently does not read their contents. We still
 * zero the buffers: there is no reason to hand the kernel garbage from our stack.
 *
 * The stock cv2003 driver fills cfg from the mode table and the WDR flag:
 *   cfg = { tbl.byte12, WDR, 1, 0, WDR, tbl.byte13 }
 * With us WDR is always off (the sensor is linear), and tbl.byte12, by comparison with
 * a live stock (mipi lane: 1), is the number of MIPI lanes. */
#define ISP_IOC_MIPI_CFG_A 0x40066955u	/* _IOR('i', 85, 6) */
#define ISP_IOC_MIPI_CFG_B 0x40036954u	/* _IOR('i', 84, 3) */

int isp_mipi_init(unsigned lanes, unsigned rate_code, int wdr)
{
	/* Stock keeps one 8-byte buffer (sub sp,sp,#8) and sends both
	 * commands into it in a row: the second rewrites only bytes [1] and [2], and
	 * the others remain from the first.
	 *
	 * The layout is set by the handlers in isp.ko:
	 *   mipiWrap_Init (0x1a468), first command 0x40066955 —
	 *     cfg[1] -> bit 0, cfg[2] -> bit 1, cfg[3] -> bit 2,
	 *     cfg[5] -> bits 12..13, cfg[4] -> bits 16..17, plus a built-in
	 *     0x6800000;
	 *   mipiCtrl_Init (0x1a38c), second command 0x40036954 —
	 *     cfg[2] = number of lanes, only 1, 2 and 4 are allowed
	 *     (ldrb r3,[r0,#2]; cmp r3,#4; cmpne (r3-1),#1; bhi refusal),
	 *     cfg[1] -> register 0x28, replicated over four bytes.
	 *
	 * The structure is filled by the sensor driver (cv2003 — 0x3860c8):
	 *   +0  = tbl.byte12        -> cfg[1] of the first command
	 *   +4  = WDR ? 1 : 0      -> cfg[2]
	 *   +8  = 1 (constant)      -> cfg[3]
	 *   +12 = 0                -> cfg[4]
	 *   +16 = WDR ? 1 : 0      -> cfg[5]
	 *   +20 = tbl.byte13       -> number of lanes in the second command
	 * The mode table is in .bss, so byte12/byte13 are not in the image:
	 * the number of lanes is known to the sensor driver itself, and phy_mode is found by trial. */
	uint8_t cfg[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	int fd, rc = 0;

	/* A separate descriptor — as in stock. */
	fd = open("/dev/isp", O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "mipi: /dev/isp: %s\n", strerror(errno));
		return -1;
	}

	cfg[1] = 0;			/* tbl.byte12, bit 0 */
	cfg[2] = wdr ? 1 : 0;		/* bit 1 */
	cfg[3] = 1;			/* stock constant, bit 2 */
	cfg[4] = 0;			/* bits 16..17 */
	cfg[5] = wdr ? 1 : 0;		/* bits 12..13 */

	if (ioctl(fd, ISP_IOC_MIPI_CFG_A, cfg) != 0) {
		fprintf(stderr, "mipi: ioctl 0x%08x: %s\n",
			ISP_IOC_MIPI_CFG_A, strerror(errno));
		rc = -1;
	} else {
		/* The second command goes into the same buffer, on top of the first.
		 * cfg[1] goes to register 0x28, replicated over four
		 * bytes (mipiCtrl_Init, 1a420..1a434). Its low byte is
		 * the data rate code: mipi_proc_show (19c44) reads the same
		 * register and looks the code up in a table of 12 entries
		 * (.rodata+0x2a9c). A live stock holds 800~999 Mbps = code 9,
		 * which agrees with 1920x1080@25, 10 bit, one lane. */
		cfg[1] = (uint8_t)rate_code;
		cfg[2] = (uint8_t)lanes;	/* tbl.byte13 */

		if (ioctl(fd, ISP_IOC_MIPI_CFG_B, cfg) != 0) {
			fprintf(stderr, "mipi: ioctl 0x%08x: %s\n",
				ISP_IOC_MIPI_CFG_B, strerror(errno));
			rc = -1;
		} else {
			printf("mipi: приёмник настроен "
			       "(линий %u, скорость код %u, WDR %s)\n",
			       lanes, rate_code, wdr ? "вкл" : "выкл");
		}
	}

	close(fd);
	return rc;
}

/* Start the ISP in the driver — the stock first step of isp_core_init. */
int isp_core_driver_start(int ispfd)
{
	/* Stock passes a buffer, but the command has no size and the driver does not read it;
	 * we pass a valid pointer so that the kernel definitely touches nothing. */
	uint32_t dummy = 0;

	if (ioctl(ispfd, ISP_IOC_START, &dummy) != 0) {
		fprintf(stderr, "isp: ioctl 0x%04x (запуск): %s\n",
			ISP_IOC_START, strerror(errno));
		return -1;
	}
	printf("isp: драйвер запустил ISP (ioctl 0x%04x)\n", ISP_IOC_START);
	return 0;
}

int isp_sensor_arm(int ispfd)
{
	/* Exactly the ioctl that stands in isp_core_resume before Isp_PkgEnable.
	 * The argument does not matter to stock (r2 keeps the address of its buffer), we pass 0. */
	if (ioctl(ispfd, ISP_IOC_ARM_VI, 0) != 0) {
		fprintf(stderr, "сенсор: ioctl 0x%04x: %s\n", ISP_IOC_ARM_VI,
			strerror(errno));
		return -1;
	}
	printf("сенсор: VI и статистика вооружены (ioctl 0x%04x)\n", ISP_IOC_ARM_VI);
	return 0;
}

int isp_sensor_kick(void)
{
	if (!sns) {
		fprintf(stderr, "сенсор: kick до подъёма\n");
		return -1;
	}
	if (sns->kick && sns->kick() != 0) {
		fprintf(stderr, "сенсор: kick не прошёл\n");
		return -1;
	}
	printf("сенсор: поток запущен (kick)\n");
	return 0;
}

void isp_sensor_down(void)
{
	if (sns && sns->deinit)
		sns->deinit();
	sns = NULL;
}
