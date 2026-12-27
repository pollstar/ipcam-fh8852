/*
 * ispown.c — пробник своего ISP: поднимает ISP через /dev/mem, без libispcore.
 *
 * Что проверяет и чем отличается от viprobe
 * -----------------------------------------
 * viprobe поднимает вход через вендорские libisp/libispcore и упирается в то,
 * что те требуют девять отображений с неизвестными физадресами. Здесь ISP
 * настраивается своим кодом по стоковой схеме (isp_core.c), а от вендорского
 * SDK остаётся только сенсор и VPSS.
 *
 * Признак успеха — не «вызовы вернули 0», а движение счётчиков кадров в
 * /proc/driver/isp: IPF PIC_START/PIC_END и ISPP PIC_START/PIC_END. Поэтому
 * пробник читает их до и после и печатает разницу: если ISP считает кадры,
 * тракт входа живой.
 *
 *   custom/tools/build.sh ispown        собрать
 *   custom/tools/probe_run.sh ispown    залить и запустить
 *
 * Шаги:
 *   --regs-only   только отобразить регистры и показать несколько, без записи;
 *                 безопасная проверка, что адрес верен и железо отвечает
 *   --no-sensor   настроить ISP, но сенсор не трогать: проверка, что запись
 *                 регистров сама по себе не роняет ядро
 *   --vpss-mem-only  дойти до поднятой памяти VPSS и остановиться, не касаясь
 *                 атрибутов канала: именно set_chn_attr роняет ядро, если
 *                 системная память не отдана драйверу
 *   --no-vpss     не поднимать VPSS: ISP и сенсор как раньше, без канала вывода.
 *                 Так пробник вёл себя до того, как появился vpss_core.c, —
 *                 и так кадров не было: приёмник MIPI молчал
 *   --no-grab     в удержании не вычитывать кадры (как было раньше): буфер
 *                 остаётся занятым, и видно переполнение входа.
 *   --hold N      после замера подождать N секунд, НЕ останавливая поток, чтобы
 *                 состояние можно было посмотреть снаружи (/proc/driver/mipi,
 *                 i2ctransfer). Без него deinit гасит стрим (0x3000=1) сразу
 *                 после выхода, и снаружи видно уже остановленный сенсор —
 *                 на этом легко сделать ложный вывод
 *   (по умолчанию) полный путь: сенсор -> ISP -> вооружить VI -> пуск -> счётчики
 *
 * Полный путь повторяет стоковый порядок (isp_core_resume, 0x354e30):
 *   сенсор: init -> сброс GPIO -> set_sns_fmt   (разрешение берётся у драйвера)
 *   ISP:    таблицы регистров -> геометрия
 *   VPSS:   память -> вход -> канал -> открытие  (vpss_core.c, мимо libdsp)
 *   ioctl 0x6919 на /dev/isp                    (вооружить VI и статистику)
 *   Isp_PkgEnable                               (пуск конвейера)
 *   сенсор: kick                                (поток пошёл)
 * и только потом замер счётчиков.
 *
 * VPSS здесь не ради вывода картинки, а ради проверки гипотезы: сенсор исправен
 * и стримит, но приёмник MIPI не считает ни кадра. У стока вход поднимается
 * вместе с FH_VPSS_SetViAttr/OpenChn, и похоже, что приёмник включается лишь
 * когда открыт канал, куда складывать кадры.
 *
 * Осторожность не лишняя: запись в регистры ISP при неверном адресе или
 * порядке уже вешала эту камеру намертво (см. doc/fullhan-api.md, «не
 * подменять размер буфера ISP»), поэтому шаги разделены и по умолчанию
 * пробник ничего не пишет дольше, чем нужно для замера.
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>	/* для снимка кадра: mmap на физическую память */

#include "isp_core.h"
#include "isp_sensor.h"
#include "vpss_core.h"
#include "isp_ae.h"
#include "isp_awb.h"
#include "media_consumers.h"
#include "venc_core.h"

/* Разрешение: ISP и VPSS у стока работают на 1080p, сенсор cv2003 больше не
 * умеет (четыре таблицы режимов, все 1080p). 1440p — апскейл в VPSS. */
#define ISP_W 1920
#define ISP_H 1080

/* Канал VPSS. Нулевой — основной тракт у стока. */
#define VPSS_CHN 0

/* Второй байт записи таблицы режимов, который сток отдаёт mipi_init
 * (tbl.byte13). Таблица лежит в .bss, значения в образе нет; нуль — то же,
 * что у остальных полей линейного режима. Если приёмник не заведётся, это
 * первое, что стоит перебрать (значения малые: 0..3). */
/* Код скорости передачи MIPI для регистра 0x28. Таблица из isp.ko
 * (.rodata+0x2a9c): 9 = 800~999 Mbps — столько держит живой сток. */
#define MIPI_RATE_CODE_DEFAULT 9

struct isp_counters {
	long ispp_start, ispp_end, ipf_start, ipf_end, overflow;
	long resets;		/* ISP Soft Reset: по одному на переполнение */
	int have_total;		/* нашли блок HISTORY TOTAL — значения надёжны */
	int ok;
};

/* Счётчики кадров из /proc/driver/isp. Разбираем по подстроке, а не по номеру
 * строки: формат вывода зависит от версии драйвера. */
static struct isp_counters read_counters(void)
{
	struct isp_counters c;
	memset(&c, 0, sizeof(c));

	FILE *f = fopen("/proc/driver/isp", "r");
	if (!f) {
		perror("/proc/driver/isp");
		return c;
	}

	char line[256];
	while (fgets(line, sizeof(line), f)) {
		/* В файле два блока с похожими именами: текущий и HISTORY TOTAL.
		 *
		 * Читаем ОБА, но «Total» имеет приоритет. Причина: текущие
		 * счётчики обнуляются при каждом сбросе ISP, а сбросов идёт по
		 * одному на кадр (измерено 400 на 401 кадр). Поэтому текущие
		 * почти всегда показывают нули, хотя кадры идут, — и запуски
		 * выглядят расходящимися на пустом месте.
		 *
		 * Строки блока Total отличаются словом «Total» перед «Count»,
		 * по нему их и узнаём. */
		long v;
		const char *colon = strrchr(line, ':');
		int is_total;

		if (!colon || sscanf(colon + 1, "%ld", &v) != 1)
			continue;

		is_total = strstr(line, "Total") != NULL;

		if (strstr(line, "ISPP PIC_START")) {
			if (is_total || !c.have_total)
				c.ispp_start = v;
		} else if (strstr(line, "ISPP PIC_END")) {
			if (is_total || !c.have_total)
				c.ispp_end = v;
		} else if (strstr(line, "IPF PIC_START")) {
			if (is_total || !c.have_total)
				c.ipf_start = v;
		} else if (strstr(line, "IPF PIC_END")) {
			if (is_total || !c.have_total)
				c.ipf_end = v;
		} else if (strstr(line, "ISPP OVERFLOW")) {
			if (is_total || !c.have_total)
				c.overflow = v;
		} else if (strstr(line, "ISP Soft Reset")) {
			/* Печатается дважды: вне блока Total и внутри него.
			 * Берём последнее встреченное. */
			c.resets = v;
			continue;
		} else {
			continue;
		}

		if (is_total)
			c.have_total = 1;
	}
	fclose(f);
	c.ok = 1;
	return c;
}

static void print_counters(const char *tag, const struct isp_counters *c)
{
	printf("%s: ISPP %ld/%ld  IPF %ld/%ld  overflow %ld  сбросов %ld%s\n",
	       tag, c->ispp_start, c->ispp_end, c->ipf_start, c->ipf_end,
	       c->overflow, c->resets,
	       c->have_total ? "" : "  (!) только текущие, Total не найден");
}

/* Несколько показательных регистров: ID, гамма-таблица, геометрия, пуск. */
static void dump_regs(void)
{
	static const struct {
		uint32_t off;
		const char *what;
	} probe[] = {
		{ 0x0000, "ID ревизии" },
		{ 0x0080, "гамма [0]" },
		{ 0x0100, "pkg ctrl" },
		{ 0x0034, "pkg mode" },
		{ 0x0130, "размер входа" },
		{ 0x0138, "размер ISP" },
		{ 0x0694, "кривая гаммы [0]" },
		{ 0x04e0, "блочная сетка" },
		{ 0x02e8, "длина строки" },
		{ 0x0490, "блоков по w/3" },
	};

	for (size_t i = 0; i < sizeof(probe) / sizeof(probe[0]); i++)
		printf("  [0x%04x] %-18s = 0x%08x\n", probe[i].off, probe[i].what,
		       isp_core_read(probe[i].off));
}

/* Выгрузить кадр из физической памяти в файл.
 *
 * Плоскости лежат раздельно: Y размером ширина*высота и UV вполовину
 * меньше (NV12-подобная упаковка, по 4:2:0). Пишем их подряд, чтобы
 * файл можно было скормить обычному просмотрщику сырых кадров.
 *
 * Шаг строки берём равным ширине: у канала 0 он с ней совпадает, что
 * видно в отчёте драйвера (поле «шаг строки» блока 0x1350 равно 0xa00
 * при ширине 2560). Если когда-нибудь не совпадёт, картинка поедет
 * косой лесенкой — это сразу заметно глазом.
 */
static void dump_frame(const char *path, const struct vpss_frame *fr)
{
	size_t y_size = (size_t)fr->width * fr->height;
	size_t c_size = y_size / 2;
	int memfd;
	FILE *f;
	void *y, *c;

	memfd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (memfd < 0) {
		fprintf(stderr, "снимок: /dev/mem: %s\n", strerror(errno));
		return;
	}
	y = mmap(NULL, y_size, PROT_READ, MAP_SHARED, memfd, fr->paddr);
	c = mmap(NULL, c_size, PROT_READ, MAP_SHARED, memfd, fr->paddr_c);
	if (y == MAP_FAILED || c == MAP_FAILED) {
		fprintf(stderr, "снимок: mmap: %s\n", strerror(errno));
		if (y != MAP_FAILED)
			munmap(y, y_size);
		if (c != MAP_FAILED)
			munmap(c, c_size);
		close(memfd);
		return;
	}

	f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "снимок: %s: %s\n", path, strerror(errno));
	} else {
		fwrite(y, 1, y_size, f);
		fwrite(c, 1, c_size, f);
		fclose(f);
		printf("снимок: %s, %ux%u, Y %zu Б + UV %zu Б\n",
		       path, fr->width, fr->height, y_size, c_size);
	}

	munmap(y, y_size);
	munmap(c, c_size);
	close(memfd);
}

int main(int argc, char **argv)
{
	/* Построчный вывод. Без этого stdout буферизуется целиком, stderr —
	 * нет, и сообщения об отказах печатаются посреди чужих строк: отказ
	 * set_ldc_cfg один раз уже был приписан соседней команде, и на его
	 * поиск ушёл целый заход. */
	setvbuf(stdout, NULL, _IOLBF, 0);

	int regs_only = 0, no_sensor = 0, no_vpss = 0, hold = 0, no_grab = 0;
	unsigned dump_every = 0;	/* --dump-every N: снимок каждого N-го кадра */
	int no_run = 0, no_kick = 0, no_frm_ctrl = 0;
	const char *dump_path = NULL;
	unsigned exposure = 0;
	unsigned gain = 0;	/* --gain: усиление сенсора в U.6, 64 = x1.0 */
	int flipmirror = -1;		/* -1 = не трогать регистр */
	/* --rearm N: переслать ARM_VI (0x6919) каждые N оборотов выборки.
	 * Проверка версии: ARM_VI ставит [0x364] = 1, по которому первое же
	 * прерывание зовёт init_isp, а тот ставит isp_pipeline_ok_flag = 1
	 * (подтверждено: .LANCHOR0+8) и заново инициализирует кольца. Если
	 * завершения кадров прекращаются потому, что флаг больше некому
	 * поднять, переотправка должна дать новые ISPP PIC_END. */
	int rearm = 0;
	int vpss_up = 0, vpss_mem_only = 0, no_arm = 0, no_start = 0, no_mipi = 0;
	int use_ae = 0;
	int use_awb = 0;	/* --awb: автоматический баланс белого */
	unsigned ae_target = 0;
	int no_consumers = 0;	/* --no-consumers: не открывать потребителей кадра */
	/* --venc: поднять и запустить кодер H.264 перед пуском конвейера.
	 * Проверяет версию о замкнутой петле «ISP -> кольцевой буфер ->
	 * кодер -> прерывание обратно в VPU»: у стока в середине каждого
	 * кадра идут события LP_WRSET/LP_DROP, которых у нас нет ни одного. */
	int use_venc = 0;
	unsigned kbps = 2048;	/* --kbps N[,M]: битрейт, и новый — с середины удержания */
	unsigned kbps2 = 0;
	const char *h264_path = NULL;	/* --h264 файл: писать поток, включает --venc */
	/* --all-chn: настроить все три канала VPSS, а не только нулевой.
	 * Сверка отчётов показала, что у стока инициализированы все три. */
	int all_chn = 0;
	/* Размер канала 0 VPSS. Ноль = как вход ISP. Сток держит здесь
	 * 2560x1440, то есть апскейл: сенсор cv2003 больше 1080p не умеет,
	 * и вход ISP у стока тоже 1080p. Ключ нужен, чтобы сравнивать с
	 * живым стоком в ОДИНАКОВОЙ геометрии выхода. */
	uint32_t chn0_w = 0, chn0_h = 0;
	/* Действующий размер канала 0: нужен и кодеру, поэтому не локальный. */
	uint32_t c0w = 0, c0h = 0;
	unsigned rate_code = MIPI_RATE_CODE_DEFAULT;
	int no_bufs = 0;
	/* Сколько кадров держать в буфере ISPP: сток считает это из
	 * полей, которых в разобранной цепочке нет, поэтому задаём ключом. */
	unsigned frames = 2;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--regs-only"))
			regs_only = 1;
		else if (!strcmp(argv[i], "--no-sensor"))
			no_sensor = 1;
		else if (!strcmp(argv[i], "--no-vpss"))
			no_vpss = 1;
		else if (!strcmp(argv[i], "--no-consumers"))
			no_consumers = 1;
		else if (!strcmp(argv[i], "--venc"))
			use_venc = 1;
		else if (!strcmp(argv[i], "--h264") && i + 1 < argc) {
			h264_path = argv[++i];
			use_venc = 1;
		}
		else if (!strcmp(argv[i], "--kbps") && i + 1 < argc)
			sscanf(argv[++i], "%u,%u", &kbps, &kbps2);
		else if (!strcmp(argv[i], "--all-chn"))
			all_chn = 1;
		/* Не включать ограничитель частоты кадров (nr=120). Проверка
		 * версии: у стока NEXT_EXPECT_PTS равен нулю, то есть
		 * ограничитель не взведён вовсе, а у нас после set_frm_ctrl
		 * ожидаемая метка оказывается МЕНЬШЕ текущей — драйвер ждёт
		 * момента, который уже прошёл. */
		else if (!strcmp(argv[i], "--no-frm-ctrl"))
			no_frm_ctrl = 1;
		/* Не применять регистры, найденные сверкой срезов. Нужен для
		 * доказательства причинности: именно с ними конвейер пошёл,
		 * и без них он обязан встать обратно. */
		else if (!strcmp(argv[i], "--no-extra-regs"))
			isp_core_no_extra(1);
		/* Не писать гамма-кривую: у живого стока она нулевая. */
		else if (!strcmp(argv[i], "--no-gamma"))
			isp_core_no_gamma(1);
		else if (!strcmp(argv[i], "--no-curve3"))
			isp_core_no_curve3(1);
		else if (!strcmp(argv[i], "--awb"))
			use_awb = 1;
		else if (!strcmp(argv[i], "--mono"))
			isp_core_mono(1);
		else if (!strcmp(argv[i], "--drc"))
			isp_core_drc(1);
		else if (!strcmp(argv[i], "--no-ispp"))
			isp_core_no_ispp(1);
		else if (!strcmp(argv[i], "--no-ispf"))
			isp_core_no_ispf(1);
		else if (!strcmp(argv[i], "--skip") && i + 2 < argc) {
			uint32_t lo = (uint32_t)strtoul(argv[++i], NULL, 0);
			uint32_t hi = (uint32_t)strtoul(argv[++i], NULL, 0);
			isp_core_skip_range(lo, hi);
		}
		/* Куда выгрузить первый пойманный кадр. */
		else if (!strcmp(argv[i], "--dump") && i + 1 < argc)
			dump_path = argv[++i];
		/* Выдержка в строках. Автоэкспозиции нет: после инициализации
		 * сенсор стоит на почти полном кадре (1347 строк из 1350), и
		 * при свете кадр пересвечен. */
		else if (!strcmp(argv[i], "--exposure") && i + 1 < argc)
			exposure = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--gain") && i + 1 < argc)
			gain = (unsigned)strtoul(argv[++i], NULL, 0);
		/* Зеркало и переворот: бит 0 flip, бит 1 mirror. У стока 3. */
		else if (!strcmp(argv[i], "--flipmirror") && i + 1 < argc) {
			flipmirror = (int)strtoul(argv[++i], NULL, 0);
		}
		/* Формат ШxВ, например --chn0 2560x1440 */
		else if (!strcmp(argv[i], "--chn0") && i + 1 < argc) {
			if (sscanf(argv[++i], "%ux%u", &chn0_w, &chn0_h) != 2) {
				fprintf(stderr, "ispown: --chn0 ждёт ШxВ, "
					"например 2560x1440\n");
				return 1;
			}
		}
		else if (!strcmp(argv[i], "--vpss-mem-only"))
			vpss_mem_only = 1;
		else if (!strcmp(argv[i], "--no-arm"))
			no_arm = 1;
		else if (!strcmp(argv[i], "--no-start"))
			no_start = 1;
		else if (!strcmp(argv[i], "--no-mipi"))
			no_mipi = 1;
		else if (!strcmp(argv[i], "--rate-code") && i + 1 < argc)
			rate_code = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--no-bufs"))
			no_bufs = 1;
		else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
			frames = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--no-grab"))
			no_grab = 1;
		else if (!strcmp(argv[i], "--no-run"))
			no_run = 1;
		else if (!strcmp(argv[i], "--no-kick"))
			no_kick = 1;
		else if (!strcmp(argv[i], "--hold") && i + 1 < argc)
			hold = atoi(argv[++i]);

		else if (!strcmp(argv[i], "--ae")) {
			use_ae = 1;
			/* Необязательное число следом — целевая яркость. */
			if (i + 1 < argc && argv[i + 1][0] >= '0'
			    && argv[i + 1][0] <= '9')
				ae_target = (unsigned)strtoul(argv[++i], NULL, 0);
		}
		else if (!strcmp(argv[i], "--dump-every") && i + 1 < argc)
			dump_every = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--rearm") && i + 1 < argc)
			rearm = atoi(argv[++i]);
		else {
			fprintf(stderr,
				"использование: %s [--regs-only] [--no-sensor]"
				" [--no-vpss] [--vpss-mem-only] [--no-arm]"
				" [--no-start] [--no-mipi] [--rate-code N]"
				" [--no-bufs] [--frames N]"
				" [--hold N] [--no-grab] [--dump-every N]"
				" [--ae [яркость]] [--awb] [--mono] [--drc]"
				" [--venc] [--h264 файл] [--kbps N[,M]]\n",
				argv[0]);
			return 2;
		}
	}

	/* Порядок стоковый (isp_core_init, 0x355f0c): сперва ioctl 0x690a на
	 * /dev/isp (в драйвере это isp_start), и только потом отображение
	 * регистров. Поэтому устройство открываем здесь, а не перед пуском. */
	/* media_process — раньше /dev/isp, иначе привязка VPSS к кодеру
	 * невозможна: см. media_process_open. */
	if (!regs_only && !no_consumers && media_process_open() < 0)
		return 1;
	int ispfd = open("/dev/isp", O_RDWR);
	if (ispfd < 0) {
		fprintf(stderr, "/dev/isp: %s\n", strerror(errno));
		return 1;
	}
	if (!no_start && isp_core_driver_start(ispfd) < 0) {
		close(ispfd);
		return 1;
	}

	if (isp_core_open() < 0) {
		close(ispfd);
		return 1;
	}

	printf("\n-- регистры до настройки --\n");
	dump_regs();

	if (regs_only) {
		printf("\n--regs-only: ничего не записано\n");
		isp_core_close();
		close(ispfd);
		return 0;
	}

	struct isp_counters before = read_counters();
	print_counters("\nсчётчики до", &before);

	/* Разрешение спрашиваем у драйвера сенсора, а не зашиваем: так делает и
	 * стоковый API_ISP_Init (get_vi_attr перед isp_core_init). ISP_W/ISP_H
	 * остаются только как запасной вариант для --no-sensor. */
	uint32_t w = ISP_W, h = ISP_H;

	if (!no_sensor) {
		printf("\n-- подъём сенсора --\n");
		if (isp_sensor_up(&w, &h) < 0) {
			isp_core_close();
			close(ispfd);
			return 1;
		}
		/* Выдержка — сразу после подъёма сенсора: таблица режима уже
		 * применена, и наше значение ляжет поверх её 1347 строк. */
		if (flipmirror >= 0) {
			isp_core_flipmirror((unsigned)flipmirror);
			if (cv2003_flipmirror((unsigned)flipmirror) == 0)
				printf("сенсор: зеркало/переворот = %d\n",
				       flipmirror);
			else
				fprintf(stderr, "сенсор: зеркало задать не "
					"удалось\n");
		}
		if (exposure) {
			if (cv2003_exposure_lines(exposure) == 0)
				printf("сенсор: выдержка %u строк\n", exposure);
			else
				fprintf(stderr, "сенсор: выдержку задать не "
					"удалось\n");
		}
		if (gain) {
			if (cv2003_gain_u6(gain) == 0)
				printf("сенсор: усиление %u (x%u.%02u)\n",
				       gain, gain / 64, (gain % 64) * 100 / 64);
			else
				fprintf(stderr, "сенсор: усиление задать не "
					"удалось\n");
		}
	}

	/* Приёмник MIPI. У стока это делает драйвер сенсора (cv2003 зовёт
	 * mipi_init из своего set_sns_fmt-пути), то есть сразу после того, как
	 * режим сенсора известен, и до настройки ISP. Число линий берём у
	 * самого сенсора: cv2003 отдаёт его по имени "lane_num". */
	if (!no_sensor && !no_mipi) {
		printf("\n-- приёмник MIPI --\n");
		unsigned lanes = 1;
		int (*attr)(char *, uint32_t *) = isp_sensor_attr_hook();
		if (attr) {
			char nm[] = "lane_num";
			uint32_t v = 0;
			if (attr(nm, &v) == 0 && v)
				lanes = v;
		}
		if (isp_mipi_init(lanes, rate_code, 0) < 0) {
			isp_sensor_down();
			isp_core_close();
			close(ispfd);
			return 1;
		}
	}

	printf("\n-- настройка ISP --\n");
	if (isp_core_init(w, h) < 0) {
		isp_sensor_down();
		isp_core_close();
		close(ispfd);
		return 1;
	}

	/* Полярности VI от сенсора — стоковый sensorDp_setAttribute2Isp стоит
	 * ровно здесь, между IspInPicCfg и пуском конвейера. Для cv2003 шаг
	 * пустой (тот на "VI_POL" отвечает -1), но порядок соблюдаем. */
	if (!no_sensor)
		isp_set_vi_pol(isp_sensor_attr_hook());

	printf("\n-- регистры после настройки --\n");
	dump_regs();

	if (no_sensor) {
		/* Группу VPU надо создать ДО выхода, иначе ядро падает.
		 *
		 * Любое закрытие /dev/isp — хоть явное, хоть при завершении
		 * процесса — ведёт в vpu_drv_release (0xee9c), а тот
		 * безусловно зовёт vpu_hw_reset -> vpu_loopbuf_reset ->
		 * vpu_get_cur_frm_pts64. Последний по адресу 0xce50 читает
		 * [vpu][0x104] + 0x1b80, а указатель группы [0x104] ставит
		 * только vpu_create_grp (0xd470) — это наш sys_init_mem.
		 * Без него указатель нулевой, чтение уходит по адресу
		 * 0x1b80 и роняет ядро; процесс остаётся зомби, камере
		 * нужна перезагрузка. Проверка в 0xce44 смотрит на
		 * [vpu][0xf8], а не на сам указатель, так что от нулевого
		 * указателя она не защищает — это изъян драйвера.
		 *
		 * Поэтому поднимаем системную память VPSS (она и создаёт
		 * группу) даже когда сенсор не трогаем. */
		if (no_start) {
			/* Конвейер не пускаем: достаточно создать группу, иначе
			 * выход уронит ядро. */
			printf("\n--no-sensor: поднимаю группу VPU, чтобы выход не ронял ядро\n");
			if (vpss_open() == 0) {
				if (vpss_sys_init_mem() != 0)
					fputs("не удалось создать группу: выход уронит"
					      " ядро, камере понадобится перезагрузка\n",
					      stderr);
				vpss_close();
			} else {
				fputs("не открылся /dev/isp для VPSS: выход уронит ядро\n",
				      stderr);
			}

			printf("\n--no-sensor --no-start: конвейер не пускаем\n");
			isp_core_close();
			close(ispfd);
			return 0;
		}
		/* Иначе идём дальше обычным путём: буферы, вооружение VI, VPSS и
		 * пуск конвейера сенсора не требуют — isp_sensor_arm это просто
		 * ioctl к /dev/isp, а геометрия взята из ISP_W/ISP_H. Так мы
		 * получаем конвейер, в который заведомо не идёт ни один кадр. */
		printf("\n--no-sensor: сенсор не трогаем, но конвейер пускаем\n");
	}

	/* Буфер кадров и статистики. У стока это API_ISP_MemInit — до
	 * вооружения VI. Без него первое же прерывание ISP роняет ядро в
	 * ispf_get_stat: обработчик пишет статистику по нулевому указателю. */
	if (!no_bufs) {
		printf("\n-- буфер кадров и статистики --\n");
		if (isp_core_alloc_bufs(ispfd, frames) < 0) {
			close(ispfd);
			isp_sensor_down();
			isp_core_close();
			return 1;
		}
	}

	/* Вооружить VI и статистику — ioctl 0x6919 к /dev/isp. В стоке он стоит
	 * ровно здесь: после настройки регистров и до Isp_PkgEnable. */
	printf("\n-- вооружение VI --\n");
	if (!no_arm && isp_sensor_arm(ispfd) < 0) {
		close(ispfd);
		isp_sensor_down();
		isp_core_close();
		return 1;
	}

	/* VPSS. Порядок стоковый и обязательный: память (системная, затем все
	 * каналы) -> вход -> атрибуты канала -> включение -> открытие. Нарушить
	 * его нельзя: без системной памяти база контекста канала нулевая и
	 * set_chn_attr роняет ядро по мусорному указателю. */
	if (!no_vpss) {
		printf("\n-- VPSS: память --\n");
		if (vpss_open() < 0)
			goto fail_vpss_open;
		if (vpss_init_mem_all() < 0)
			goto fail_vpss;

		/* Шаг для осторожной проверки: память поднята, атрибутов канала
		 * ещё не касались. Именно set_chn_attr роняет ядро, если база
		 * контекста нулевая, — так что это граница безопасного. */
		if (vpss_mem_only) {
			printf("\n--vpss-mem-only: память поднята, дальше не идём\n");
			vpss_close();
			close(ispfd);
			isp_sensor_down();
			isp_core_close();
			return 0;
		}

		printf("\n-- VPSS: вход %ux%u --\n", w, h);
		if (vpss_set_vi_attr(w, h) < 0)
			goto fail_vpss;

		/* Канал 0 может быть больше входа: VPSS умеет апскейл, и
		 * именно так работает сток (вход 1920x1080, канал 2560x1440). */
		c0w = chn0_w ? chn0_w : w;
		c0h = chn0_h ? chn0_h : h;

		printf("\n-- VPSS: канал %u, %ux%u%s --\n", VPSS_CHN, c0w, c0h,
		       (c0w != w || c0h != h) ? " (апскейл)" : "");

		/* Порядок ниже снят с трассы стока (шаги 15-25) и отличается
		 * от прежнего нашего по трём пунктам сразу.
		 *
		 * Первое: enable идёт ОДИН раз и ДО настройки каналов, а не
		 * по разу на канал после set_chn_attr. Это включение всего
		 * тракта, а не канала.
		 *
		 * Второе: за ним сразу set_ldc_cfg с геометрией ВХОДА —
		 * драйвер сверяет ширину с [dev+0x140], где размер кадра до
		 * апскейла, и на 2560 отвечает «need:[20~1920]».
		 *
		 * Третье, и самое важное: каждый канал настраивается ТРОЙКОЙ
		 * set_chn_attr -> open_chn -> set_vomode, а не парой. Третья
		 * команда (nr=164, vpu_usr_set_vomode 0x12380) — не «режим
		 * видеовыхода», как можно решить по имени: она зовёт
		 * vpu_set_chn_size_and_vomode (0x11658), а тот —
		 * vpu_set_chn_output (0x13308) и vpu_loopbuf_init_cfg
		 * (0x18954). То есть именно здесь настраиваются выход канала
		 * и его кольцевой буфер. У нас они не настраивались вовсе:
		 * память под каналы отводилась, а кольцо оставалось пустым. */
		if (vpss_enable(VPSS_CHN) < 0)
			goto fail_vpss;
		vpss_set_ldc_off(w, h);
		if (vpss_set_chn_attr(VPSS_CHN, c0w, c0h) < 0)
			goto fail_vpss;
		if (vpss_open_chn(VPSS_CHN) < 0)
			goto fail_vpss;
		vpss_up = 1;
		/* Режим SCAN = 1. Таблица имён лежит в .rodata isp.ko по
		 * 0x1aac0, шаг 10 байт: BLK, SCAN, TILE192, TILE224, TILE256,
		 * RGB888, YUYV. Сходится с проверками cmp #1 и cmp #5 в
		 * vpu_set_chn_size_and_vomode. Сток держит на каналах 0 и 1
		 * SCAN, на канале 2 RGB888 — видно в его /proc/driver/vpu. */
		vpss_set_vo_mode(VPSS_CHN, VPSS_VO_SCAN);


		/* --all-chn: настроить ещё два канала, как сток.
		 *
		 * Зачем. Сверка нашего /proc/driver/vpu со стоковым дала
		 * единственное расхождение по существу: у стока все три
		 * канала инициализированы, у нас каналы 1 и 2 помечены
		 * «PARAM INFO: NOT INIT». Память под них выделена (адреса в
		 * отчёте есть, их отводит vpss_init_mem), а геометрия не
		 * задана. Признак настроенности — поле [канал+0x284], его
		 * ставит vpu_set_chn_attr (isp.ko 0x11e5c), то есть команда
		 * VPSS_SET_CHN_ATTR, которую мы шлём только нулевому каналу.
		 *
		 * Геометрия взята из отчёта работающего стока:
		 *   канал 1 — 704x576  SCAN,    25 к/с (второй поток);
		 *   канал 2 — 512x288  RGB888,   5 к/с (вход детектора).
		 * Режим вывода канала 2 у стока RGB888, но vpss_set_vo_mode
		 * здесь не зовём: проверяем ровно одну вещь — влияет ли сама
		 * инициализация каналов на остановку кадров. Лишние команды
		 * смазали бы ответ.
		 *
		 * Проверяемая версия: ISPP встаёт, потому что кадр некому
		 * забрать со всех выходов сразу. Если версия верна, PIC_END
		 * перестанет замирать на двойке. */
		if (all_chn) {
			static const struct {
				unsigned chn;
				uint32_t w, h, mode;
			} extra[] = {
				{ 1, 704, 576, VPSS_VO_SCAN },
				{ 2, 512, 288, VPSS_VO_RGB888 },
			};

			for (unsigned i = 0; i < 2; i++) {
				printf("\n-- VPSS: канал %u (%ux%u) --\n",
				       extra[i].chn, extra[i].w, extra[i].h);
				if (vpss_set_chn_attr(extra[i].chn, extra[i].w,
						      extra[i].h) < 0)
					goto fail_vpss;
				if (vpss_open_chn(extra[i].chn) < 0)
					goto fail_vpss;
				/* Тройка целиком, вместе с настройкой выхода
				 * и кольца: без третьей команды канал открыт,
				 * но писать ему некуда. */
				vpss_set_vo_mode(extra[i].chn, extra[i].mode);
			}
		}
	}

	/* Потребители кадра — ДО пуска конвейера, как у стока: в его трассе
	 * fh_media_open/hhe_open/jpeg_open/bgm_open идут перед тем, как
	 * пойдут кадры. Без них vpu_check_idle некого спросить про
	 * освобождение буфера (media_object_is_buf_used обходит пустой
	 * список потребителей), кадр не забирается и конвейер срывается в
	 * переполнение. */
	if (!no_consumers)
		media_consumers_open();
	else
		puts("\n--no-consumers: потребителей кадра не открываю");

	/* Кодер — ПОСЛЕ media_consumers_open(), и порядок здесь проверен
	 * замером, а не выведен из общих соображений.
	 *
	 * Замер на чистой системе, одним запуском, двумя порядками:
	 *   enc первым, без media_process -> open даёт EPERM, причём в
	 *     dmesg НЕТ ни строки «ENC HW IRQ», то есть отказ наступает
	 *     даже не внутри hhe_open;
	 *   media_process, затем enc       -> открываются оба.
	 * Стоковое приложение держит /dev/media_process открытым, поэтому у
	 * него кодер открывается всегда; стоило убить сток и попробовать на
	 * голой системе — EPERM. /dev/media_process поднимает общий слой, от
	 * которого зависит fh_veu_register_interrupt: она шлёт сопроцессору
	 * команду 0x00144307 (vbus_mesg_write), и без этого слоя получает
	 * 0x8042FFD4, а hhe_open превращает это в -1 = EPERM.
	 *
	 * Это обратно правилу, записанному в памяти проекта под именем
	 * st426-venc-device-order («media_process только после настройки
	 * кодера»). Правило верно для ПОРЯДКА IOCTL: media_process, открытый
	 * между SET_SYS_ADDR и настройкой канала, ломал SET_CHN_CONFIG. Для
	 * самого open() порядок обязан быть обратным. Здесь media_consumers
	 * открывает media_process один раз в начале и держит до конца, так
	 * что внутрь настройки кодера открытие не попадает. */
	/* Последовательность стока перед пуском потока, снятая с трассы:
	 *
	 *   ... открытие каналов, после каждого nr=164 ...
	 *   nr=120  set_frm_ctrl_cfg
	 *   nr=107  get_vi_attr   -> ПОБОЧНО vpu_unfreeze_video
	 *   nr=165  -> vpu_disable(0)
	 *   nr=107  get_vi_attr   -> ПОБОЧНО vpu_unfreeze_video ещё раз
	 *   ... и только потом идут кадры
	 *
	 * Размораживание здесь не случайность: пока признак [группа+0x318]
	 * взведён, ветка PIC_START (isp.ko 0x129e4) не обновляет текущий
	 * индекс буфера. Снимает признак только vpu_unfreeze_video, а зовётся
	 * она как побочный эффект чтения атрибутов входа. */
	if (vpss_up) {
		uint32_t vi[3] = { 0, 0, 0 };

		/* nr=120, двадцать шестой ioctl стока: идёт после того, как
		 * все каналы настроены, и до первого чтения атрибутов входа.
		 * Второе слово у стока нулевое; что оно значит, по коду
		 * vpu_set_frm_ctrl_cfg (0x15a74) не видно — там проверяется
		 * только номер канала и границы значения. */
		/* 25 кадров за секунду — ровно то, что показывает MIPI.
		 * Нули драйвер отвергает: верхняя граница числителя считается
		 * как 600 * знаменатель. */
		if (!no_frm_ctrl)
			vpss_set_frm_ctrl(VPSS_CHN, 25, 1);
		else
			puts("VPSS: ограничитель частоты кадров не включаю");
		/* Чтение (nr=164) только теперь: при [канал+0x284] == 0 ветка
		 * 0x15dfc отвечает отказом 0x80094008, а поле взводится лишь
		 * после того, как геометрия канала задана. Раньше вызов стоял
		 * сразу за open_chn и поэтому всегда отказывал. */
		{
			uint32_t fc[2] = { VPSS_CHN, 0 };

			if (vpss_get_frm_ctrl(fc) == 0)
				printf("VPSS: частота кадров канала %u = %u/%u\n",
				       VPSS_CHN, fc[1] & 0xffff, fc[1] >> 16);
		}
		vpss_get_vi_attr(vi);
		/* nr=165. Прошлый разбор считал эту команду «выключить всё»:
		 * ветка 0xac04, куда ведёт сравнение, оказалась отказом
		 * 0x80094087, а не обработчиком. Настоящий vpu_disable лежит
		 * на 0xac10 и отвечает на nr=114. Здесь же vpu_open_ycmean
		 * (0xf428) — он взводит [группа+0x248], без чего nr=128
		 * (чтение средней яркости) отвечает отказом. Сток шлёт эту
		 * пару ровно в таком порядке: 107, 165, 107. */
		vpss_open_ycmean();
		if (vpss_get_vi_attr(vi) == 0)
			printf("VPSS: видео разморожено (вход %ux%u)\n",
			       vi[0], vi[1]);
	}

	if (use_venc && no_consumers) {
		fputs("\n--venc несовместим с --no-consumers: кодер не откроется"
		      " без /dev/media_process\n", stderr);
		use_venc = 0;
	}
	if (use_venc) {
		printf("\n-- кодер H.264 --\n");
		/* Кодер кодирует то, что отдаёт канал VPSS, а не вход ISP:
		 * при апскейле это разные размеры. */
		struct venc_cfg vc = { .chn = 0, .w = c0w ? c0w : ISP_W,
				       .h = c0h ? c0h : ISP_H, .fps = 25,
				       .gop = 50, .kbps = kbps, .profile = 77 };

		if (venc_up(&vc) < 0
		    || venc_start(media_consumers_fd(MEDIA_CONS_MEDIA),
				  VPSS_CHN) < 0) {
			fputs("кодер не поднялся, дальше не иду\n", stderr);
			media_consumers_close();
			goto fail_vpss;
		}
	}

	printf("\n-- пуск конвейера --\n");
	if (isp_core_start() < 0) {
		venc_down();
		close(ispfd);
		media_consumers_close();
		isp_sensor_down();
		isp_core_close();
		return 1;
	}

	/* Поток с сенсора — последним, уже по запущенному конвейеру.
	 * --no-kick: конвейер поднят, а поток не пускаем. Нужно, чтобы
	 * отделить переполнение от прихода кадров. */
	if (no_kick || no_sensor) {
		printf("\n%s: поток не пускаю, конвейер работает вхолостую\n",
		       no_sensor ? "--no-sensor" : "--no-kick");
		goto after_kick;
	}
	printf("\n-- поток с сенсора --\n");
	if (isp_sensor_kick() < 0) {
		venc_down();
		close(ispfd);
		media_consumers_close();
		isp_sensor_down();
		isp_core_close();
		return 1;
	}

after_kick:
	/* Две секунды: при 25 к/с этого хватит, чтобы счётчики ушли заметно
	 * вперёд, и мало, чтобы что-то переполнилось. */
	sleep(2);

	struct isp_counters after = read_counters();
	print_counters("\nсчётчики после", &after);

	if (before.ok && after.ok) {
		long d_ipf = after.ipf_start - before.ipf_start;
		long d_ispp = after.ispp_start - before.ispp_start;
		printf("\nприрост за 2 с: IPF %+ld, ISPP %+ld\n", d_ipf, d_ispp);
		if (d_ipf > 0 || d_ispp > 0)
			printf("ISP СЧИТАЕТ КАДРЫ — вход живой\n");
		else
			printf("кадров нет: ISP настроен, но картинка в него не идёт"
			       " (ожидаемо без сенсора — его поднимает viprobe)\n");
	}

	printf("\n-- регистры напоследок --\n");
	dump_regs();

	if (hold) {
		printf("\n--hold %d: поток не останавливаю, смотрите снаружи\n", hold);
		fflush(stdout);

		/* Пока кадр не забран, его буфер занят, и следующий железу
		 * писать некуда: вход переполняется, драйвер сбрасывает ISP.
		 * Поэтому в удержании не просто спим, а вычитываем кадры —
		 * ровно это и делает сток в своём потоке захвата. */
		if (vpss_up && !no_grab) {
			unsigned got = 0, failed = 0, runs = 0, run_err = 0;
			unsigned rearms = 0;
			FILE *h264 = NULL;
			unsigned vf = 0, vkey = 0, vbytes = 0;
			uint64_t vpts0 = 0, vpts = 0;

			if (h264_path && !(h264 = fopen(h264_path, "wb")))
				perror(h264_path);
			unsigned ae_on = 0, ae_acts = 0;
			unsigned last_frame_luma = 0;
			time_t end = time(NULL) + hold;

			/* Автоэкспозиция. Шаг делается не каждый оборот:
			 * измерение отстаёт от действия на кадр-другой, и
			 * частые шаги дают раскачку вместо схождения. */
			if (use_ae && isp_ae_init(ae_target) == 0)
				ae_on = 1;
			unsigned awb_acts = 0;
			if (use_awb)
				isp_awb_init();

			while (time(NULL) < end) {
				struct vpss_frame fr;
				int idx;

				/* Оборот рабочего цикла ISP: он проворачивает
				 * тройные кольца буферов. Делаем его ПЕРЕД
				 * ожиданием кадра, иначе ждать нечего. */
				if (!no_run) {
					if (isp_core_run_once(ispfd) == 0)
						runs++;
					else if (++run_err > 3)
						no_run = 1;
				}

				/* Переотправка ARM_VI, если просили. */
				if (rearm && (failed + got) % rearm == 0) {
					if (isp_sensor_arm(ispfd) == 0)
						rearms++;
				}

				/* Поток кодера. Кадры берём все, что накопились:
				 * venc_get ждёт сам, поэтому зовём его один раз
				 * на оборот. Кадр с канала VPSS при этом тоже
				 * забираем — кодеру он не мешает: занятость
				 * буфера драйвер спрашивает у обоих. */
				if (kbps2 && time(NULL) >= end - hold / 2) {
					printf("h264: битрейт на ходу -> %u: %s\n", kbps2,
					       venc_set_bitrate(kbps2) ? "отказ" : "принят");
					kbps2 = 0;
				}
				if (use_venc) {
					struct venc_stream vs;

					if (venc_get(&vs) == 1) {
						unsigned k;

						if (vf < 3)
							printf("h264: кадр %u: тип %u, NAL %u,"
							       " %u Б, pts %llu\n",
							       vf, vs.type, vs.nnal, vs.len,
							       (unsigned long long)vs.pts_us);
						for (k = 0; k < vs.nnal; k++) {
							if (vf < 3)
								printf("  NAL %u: %p, %u Б\n",
								       vs.nal[k].type,
								       (const void *)vs.nal[k].data,
								       vs.nal[k].len);
							if (h264)
								fwrite(vs.nal[k].data, 1,
								       vs.nal[k].len, h264);
						}
						if (!vf)
							vpts0 = vs.pts_us;
						vpts = vs.pts_us;
						vf++;
						vkey += vs.key;
						vbytes += vs.len;
						venc_release(&vs);
					}
				}

				/* Ждём коротко: иначе рабочий цикл простаивает
				 * целую секунду на каждом обороте. */
				idx = vpss_get_frame(VPSS_CHN, 60, &fr);

				/* Шаг регулятора раз в 8 оборотов. */
				if (ae_on && (runs % 8) == 0) {
					struct isp_ae_info ai;

					if (isp_ae_step(&ai) > 0) {
						ae_acts++;
						/* Яркость САМОГО кадра — чтобы
						 * видеть, следует ли выход за
						 * статистикой. Считаем по той же
						 * плоскости Y, что отдаёт VPSS. */
						printf("ae: яркость %3u -> цель %3u,"
						       " выдержка %4u, усиление %4u,"
						       " кадр %3u\n",
						       ai.luma, ai.target,
						       ai.intt, ai.gain,
						       last_frame_luma);
					}
				}

				/* Баланс белого — между шагами экспозиции: сенсор
				 * он не трогает, пишет только регистры ISP. */
				if (use_awb && (runs % 8) == 4) {
					struct isp_awb_info wi;

					if (isp_awb_step(&wi) > 0) {
						awb_acts++;
						printf("awb: R %4u, B %4u (512 = x1),"
						       " серых ячеек %u\n",
						       wi.r_gain, wi.b_gain, wi.cells);
					}
				}

				if (idx < 0) {
					if (++failed <= 3)
						puts("кадр не пришёл за 60 мс");
					/* Раньше здесь стоял выход по failed > 200.
					 * Он срабатывал через ~12 с и обрывал опыт
					 * ДО конца удержания, а дальше пробник
					 * останавливал сенсор — из-за чего итог
					 * выходил одинаковым (401/2) при --hold 20,
					 * 30 и 50, и это легко было принять за
					 * остановку самого тракта. Теперь границу
					 * ставит только время удержания. */
					continue;
				}
				/* Яркость кадра — для сверки со статистикой.
				 * Берём редкую выборку (каждый 997-й пиксель,
				 * число простое, чтобы не попасть в шаг строки):
				 * полный проход по 2 МиБ на каждом обороте съел
				 * бы весь рабочий цикл. */
				if (ae_on && (got % 8) == 0) {
					int mf = open("/dev/mem", O_RDONLY | O_SYNC);

					if (mf >= 0) {
						size_t len = (size_t)fr.width * fr.height;
						const unsigned char *p8 =
							mmap(NULL, len, PROT_READ,
							     MAP_SHARED, mf, fr.paddr);

						if (p8 != MAP_FAILED) {
							unsigned long acc = 0;
							unsigned n = 0;
							size_t k;

							for (k = 0; k < len; k += 997) {
								acc += p8[k];
								n++;
							}
							if (n)
								last_frame_luma =
									(unsigned)(acc / n);
							munmap((void *)p8, len);
						}
						close(mf);
					}
				}

				if (got == 0) {
					printf("первый кадр: %ux%u, буфер %u, "
					       "Y 0x%08x, UV 0x%08x, "
					       "плоскостей %u, формат %u\n",
					       fr.width, fr.height, fr.index,
					       fr.paddr, fr.paddr_c,
					       fr.planes, fr.format);
					/* Снимок кадра: читаем Y и UV прямо из
					 * физической памяти через /dev/mem.
					 * Делаем это ДО разблокировки — пока
					 * буфер за нами, железо его не трогает
					 * и картинка не поедет. */
					if (dump_path)
						dump_frame(dump_path, &fr);
				} else if (dump_every && got % dump_every == 0) {
					/* Серия снимков за ОДИН прогон. Нужна,
					 * чтобы менять регистры сенсора снаружи
					 * (snsregs w ...) прямо во время потока и
					 * сравнивать кадры до и после. Перезапуск
					 * пробника для этого не годится: он
					 * переинициализирует весь ISP, и тогда
					 * нельзя сказать, что подействовало —
					 * новый регистр или новая настройка. */
					char path[256];
					snprintf(path, sizeof(path), "%s.%u",
						 dump_path ? dump_path : "/tmp/frame",
						 got);
					dump_frame(path, &fr);
					printf("снимок %u -> %s\n", got, path);
					fflush(stdout);
				}
				got++;
				vpss_release_frame(VPSS_CHN, fr.index);
			}
			if (use_venc)
				printf("h264: кадров %u (ключевых %u), %u Б,"
				       " %.2f с по PTS, %.1f кбит/с\n",
				       vf, vkey, vbytes, (vpts - vpts0) / 1e6,
				       vpts > vpts0 ? vbytes * 8000.0 / (vpts - vpts0) : 0);
			if (h264 && fclose(h264))
				perror(h264_path);
			printf("забрано кадров: %u, не дождались: %u, "
			       "оборотов рабочего цикла: %u, "
			       "переотправок ARM_VI: %u\n",
			       got, failed, runs, rearms);
			if (use_awb) {
				struct isp_awb_info wi = { 0 };

				isp_awb_step(&wi);
				printf("awb: итог — R %u, B %u, серых ячеек %u, "
				       "вмешательств %u\n",
				       wi.r_gain, wi.b_gain, wi.cells, awb_acts);
			}
			if (ae_on) {
				struct isp_ae_info ai;

				if (isp_ae_step(&ai) >= 0)
					printf("ae: итог — яркость %u при цели %u, "
					       "выдержка %u, усиление %u/64, "
					       "вмешательств %u\n",
					       ai.luma, ai.target, ai.intt,
					       ai.gain, ae_acts);
				isp_ae_close();
			}
		} else {
			sleep(hold);
		}

		struct isp_counters late = read_counters();
		print_counters("счётчики в конце удержания", &late);
	}

	venc_stop();
	if (vpss_up) {
		if (all_chn) {
			vpss_chn_down(2);
			vpss_chn_down(1);
		}
		vpss_chn_down(VPSS_CHN);
	}
	vpss_close();
	/* media_process — только после /dev/isp, иначе прерывание VPU ходит по
	 * освобождённой памяти и роняет ядро (media_consumers.c). */
	venc_down();
	close(ispfd);
	media_consumers_close();
	isp_sensor_down();
	isp_core_close();
	return 0;

fail_vpss:
	vpss_close();
fail_vpss_open:
	venc_down();
	close(ispfd);
	media_consumers_close();
	isp_sensor_down();
	isp_core_close();
	return 1;
}
