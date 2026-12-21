/*
 * isp_sensor.c — сведение драйвера сенсора со своим ISP, без libisp/libispcore.
 *
 * Зачем отдельный файл
 * --------------------
 * isp_core.c настраивает регистры ISP (см. его шапку). Но кадры с этого не пойдут:
 * нужен ещё сенсор, а у вендора его поднимают API_ISP_SensorInit / SetSensorFmt /
 * SensorKick, то есть как раз та библиотека, от которой мы ушли. Здесь эти шаги
 * выполняются напрямую: драйвер сенсора — это таблица struct isp_sensor_if
 * (cv2003_sensor.c, Sensor_Create), и её хуки можно звать самому.
 *
 * Что именно делает вендорская обвязка — выяснено по стоку, а не угадано
 * (ipcam V1.1.1 17.0.x, символы целы):
 *
 *   API_ISP_SensorInit   -> sensor->init()
 *   API_ISP_SetSensorFmt -> sensor->set_sns_fmt(format)
 *   API_ISP_Init         -> get_vi_attr, isp_core_set_mode(h), isp_core_init(attr,w,h)
 *   API_ISP_SensorKick   -> sensor->kick()
 *
 * Порядок — из стокового _media_driver_config (0x30d99c) и isp_core_resume (0x354e30).
 *
 * Чего здесь НЕТ и почему
 * ----------------------
 * Регистров VI (0x1a4/0x1a8/0x1ac/0x1b0) мы не трогаем. Это проверено, а не
 * предположено: во всём стоковом бинарнике их пишет ровно одна функция,
 * isp_core_set_vi_gen_cfg, и её НИКТО НЕ ЗОВЁТ — единственный путь к ней,
 * API_ISP_SetViGenCfg, не вызывается нигде. Значит сток получает кадры, ни разу
 * их не записав: приём данных с MIPI поднимает сам драйвер isp.ko. Писать их
 * «на всякий случай» было бы расхождением со стоком в самом чувствительном месте.
 *
 * Зато обязателен ioctl 0x6919 между настройкой регистров и пуском конвейера:
 * в isp_core_resume он стоит ровно там, а в нашем isp.ko обрабатывается тем же
 * голым кодом без movt (драйвер обнуляет 180 байт своего состояния с +0x284 и
 * поднимает два флага). Без него статистика и приём кадров не включены.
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

/* Сброс сенсора: GPIO 13, имя как у стокового ipcam — /sys/class/gpio/GPIO<N>/value
 * (именно GPIO заглавными, не gpio). Стоковый порядок: 0, пауза 10 мс, 1. */
#define SENSOR_RESET_GPIO 13

/* Формат режима для set_sns_fmt: 0x0203 — это FORMAT_1080P25, то же значение,
 * что стоковый ipcam передаёт в API_ISP_SetSensorFmt для нашего sensor_id. */
#define SENSOR_FMT_1080P25 0x0203

/* ioctl, которым сток вооружает VI и статистику перед Isp_PkgEnable.
 * Голая команда без размера: в стоке `movw r1,#0x6919` и никакого movt. */
#define ISP_IOC_ARM_VI 0x6919

/* Запуск ISP в драйвере. Стоковый isp_core_init (0x355f0c) шлёт его ПЕРВЫМ,
 * ещё до того, как отобразит регистры: в драйвере команда уводит в isp_start
 * (isp_ioctl 0x4ea0). Голая команда без размера — movw r1,#0x690a и никакого
 * movt, как и у 0x6919. Без неё ISP в драйвере не запущен, сколько регистров
 * ни пиши. */
#define ISP_IOC_START 0x690au

/* Предел линий MIPI, который ISP объявляет сенсору. Значение из стока:
 * isp_core_set_mipi_lane_num_to_sensor зовёт хук с r0 = 2. */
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

/* Недоступный GPIO — не повод останавливаться: на части плат он не экспортирован,
 * а сенсор при этом уже не в сбросе. Но молчать нельзя, иначе «кадров нет» будет
 * выглядеть загадкой. */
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

/* ------------------------------------------------------------------ сам подъём */

int isp_sensor_up(uint32_t *width, uint32_t *height)
{
	sns = Sensor_Create();
	if (!sns) {
		fprintf(stderr, "сенсор: Sensor_Create вернул NULL\n");
		return -1;
	}
	printf("сенсор: драйвер \"%s\"\n", sns->name ? (char *)sns->name : "?");

	/* Сенсор на плате распаян намертво, но спросить стоит: это заодно проверяет,
	 * что шина I2C жива и адрес верен, до всякой настройки. */
	if (sns->is_sensor_connect && sns->is_sensor_connect() != 1) {
		fprintf(stderr, "сенсор: не отвечает по I2C (Chip ID не сошёлся)\n");
		return -1;
	}

	/* Разрешение берём у самого драйвера, а не зашиваем: get_vi_attr — это то,
	 * что в стоке читает API_ISP_Init перед isp_core_init. */
	ISP_VI_ATTR_S attr;
	memset(&attr, 0, sizeof attr);
	if (!sns->get_vi_attr || sns->get_vi_attr(&attr) != 0) {
		fprintf(stderr, "сенсор: get_vi_attr не отдал параметры\n");
		return -1;
	}
	/* Берём именно обработанный размер (u16PicWidth/Height), а не оконный:
	 * стоковый API_ISP_Init читает из структуры смещения +28/+30, а это в
	 * ISP_VI_ATTR_S ровно u16PicHeight и u16PicWidth. */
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

	/* Сколько линий MIPI разрешает ISP — сенсору надо СКАЗАТЬ, и до init.
	 * Стоковый API_ISP_SensorInit (0x3445e0) состоит ровно из двух вызовов:
	 *   isp_core_set_mipi_lane_num_to_sensor()   -> sns->set_lane_num_max(2)
	 *   isp_core_init_sensor()                   -> sns->init()
	 * Первый из них я раньше пропускал. Двойка зашита в сток намертво
	 * (mov r0, #2 в 0x354c18), это предел ISP, а не желание сенсора: cv2003
	 * ответит своей единицей через get_sns_reg_info("lane_num"). */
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

	/* Стоковый порядок: сброс по GPIO стоит МЕЖДУ init и set_sns_fmt. */
	sensor_reset();

	if (sns->set_sns_fmt && sns->set_sns_fmt(SENSOR_FMT_1080P25) != 0) {
		fprintf(stderr, "сенсор: set_sns_fmt(0x%04x) не прошёл\n",
			SENSOR_FMT_1080P25);
		return -1;
	}
	printf("сенсор: режим 0x%04x задан\n", SENSOR_FMT_1080P25);
	return 0;
}

/* Хук get_sensor_attribute драйвера сенсора — нужен ISP, чтобы спросить
 * полярности VI (стоковый vi_pol). NULL, если сенсор не поднят или хука нет. */
int (*isp_sensor_attr_hook(void))(char *name, uint32_t *value)
{
	if (!sns || !sns->get_sensor_attribute)
		return NULL;
	/* Подпись в SDK объявлена через FH_UINT32, это тот же uint32_t. */
	return (int (*)(char *, uint32_t *))sns->get_sensor_attribute;
}

/* Настройка приёмника MIPI — стоковый mipi_init (0x3873a0).
 *
 * Это и есть то, чего не хватало: приёмник настраивает ДРАЙВЕР по команде,
 * регистров MIPI в адресном пространстве нет вовсе (у живого стока ровно одно
 * отображение /dev/mem на 0xe8400000, как у нас).
 *
 * Сток открывает /dev/isp ОТДЕЛЬНЫМ дескриптором, шлёт две команды и закрывает
 * его — отсюда второй fd /dev/isp, который видно в /proc/PID/fd живого стока.
 * Повторяем ровно так же: чужой дескриптор мог бы быть в другом состоянии.
 *
 * Шесть слов конфигурации сток раскладывает по двум байтовым буферам:
 *   cfg[0]    -> вторая команда, байт [1]
 *   cfg[1]    -> первая: бит 0 в байт [1], бит 1 в байт [2]
 *   cfg[2..4] -> первая, байты [3], [4], [5]
 *   cfg[5]    -> вторая, байт [2]
 * Байт [0] обоих буферов сток не заполняет (там мусор со стека), и обе команды
 * объявлены _IOR, то есть драйвер их содержимое, похоже, не читает. Мы всё же
 * обнуляем буферы: отдавать ядру мусор со своего стека незачем.
 *
 * Драйвер cv2003 стока заполняет cfg из таблицы режимов и флага WDR:
 *   cfg = { tbl.byte12, WDR, 1, 0, WDR, tbl.byte13 }
 * У нас WDR всегда выключен (сенсор линейный), а tbl.byte12 по сопоставлению с
 * живым стоком (mipi lane: 1) — число линий MIPI. */
#define ISP_IOC_MIPI_CFG_A 0x40066955u	/* _IOR('i', 85, 6) */
#define ISP_IOC_MIPI_CFG_B 0x40036954u	/* _IOR('i', 84, 3) */

int isp_mipi_init(unsigned lanes, unsigned rate_code, int wdr)
{
	/* Сток держит один буфер на 8 байт (sub sp,sp,#8) и шлёт в него обе
	 * команды подряд: вторая переписывает только байты [1] и [2], а
	 * остальные остаются от первой.
	 *
	 * Раскладку задают обработчики в isp.ko:
	 *   mipiWrap_Init (0x1a468), первая команда 0x40066955 —
	 *     cfg[1] -> бит 0, cfg[2] -> бит 1, cfg[3] -> бит 2,
	 *     cfg[5] -> биты 12..13, cfg[4] -> биты 16..17, плюс вшитое
	 *     0x6800000;
	 *   mipiCtrl_Init (0x1a38c), вторая команда 0x40036954 —
	 *     cfg[2] = число линий, допустимы только 1, 2 и 4
	 *     (ldrb r3,[r0,#2]; cmp r3,#4; cmpne (r3-1),#1; bhi отказ),
	 *     cfg[1] -> регистр 0x28, размноженный по четырём байтам.
	 *
	 * Структуру заполняет драйвер сенсора (cv2003 — 0x3860c8):
	 *   +0  = tbl.byte12        -> cfg[1] первой команды
	 *   +4  = WDR ? 1 : 0      -> cfg[2]
	 *   +8  = 1 (константа)    -> cfg[3]
	 *   +12 = 0                -> cfg[4]
	 *   +16 = WDR ? 1 : 0      -> cfg[5]
	 *   +20 = tbl.byte13       -> число линий во второй команде
	 * Таблица режимов лежит в .bss, поэтому byte12/byte13 в образе нет:
	 * число линий знает сам драйвер сенсора, а phy_mode подбирается. */
	uint8_t cfg[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	int fd, rc = 0;

	/* Отдельный дескриптор — как у стока. */
	fd = open("/dev/isp", O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "mipi: /dev/isp: %s\n", strerror(errno));
		return -1;
	}

	cfg[1] = 0;			/* tbl.byte12, бит 0 */
	cfg[2] = wdr ? 1 : 0;		/* бит 1 */
	cfg[3] = 1;			/* константа стока, бит 2 */
	cfg[4] = 0;			/* биты 16..17 */
	cfg[5] = wdr ? 1 : 0;		/* биты 12..13 */

	if (ioctl(fd, ISP_IOC_MIPI_CFG_A, cfg) != 0) {
		fprintf(stderr, "mipi: ioctl 0x%08x: %s\n",
			ISP_IOC_MIPI_CFG_A, strerror(errno));
		rc = -1;
	} else {
		/* Вторая команда — в тот же буфер, поверх первой.
		 * cfg[1] уходит в регистр 0x28, размноженный по четырём
		 * байтам (mipiCtrl_Init, 1a420..1a434). Его младший байт —
		 * код скорости передачи: mipi_proc_show (19c44) читает тот
		 * же регистр и ищет код в таблице из 12 записей
		 * (.rodata+0x2a9c). Живой сток держит 800~999 Mbps = код 9,
		 * что сходится с 1920x1080@25, 10 бит, одна линия. */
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

/* Запустить ISP в драйвере — стоковый первый шаг isp_core_init. */
int isp_core_driver_start(int ispfd)
{
	/* Буфер сток передаёт, но команда без размера, и драйвер его не читает;
	 * передаём валидный указатель, чтобы ядро точно ничего не трогало. */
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
	/* Ровно тот ioctl, что стоит в isp_core_resume перед Isp_PkgEnable.
	 * Аргумент стоку не важен (в r2 остаётся адрес его буфера), передаём 0. */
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
