/*
 * viprobe.c — пробник ЗАХВАТА: сенсор -> ISP -> VPSS.
 *
 * Пробник firstframe довёл кодер до START_RECV_PIC, и тот ждёт картинку. Картинки нет,
 * потому что не запущен вход: сенсор и ISP. Этот пробник поднимает именно вход и
 * проверяет, пошли ли кадры — по счётчикам ISP в /proc/driver/isp.
 *
 * Почему отдельный файл, а не продолжение firstframe: тот уже работает и линкуется
 * только с libdsp/libvmm, а здесь нужны libisp/libispcore (и с ними обёртка над
 * __assert). Ломать рабочий пробник ради нового нет причины — у каждого свой main().
 *
 *   custom/tools/build.sh viprobe       собрать
 *   custom/tools/probe_run.sh viprobe   залить на камеру и запустить
 *
 * Порядок вызовов взят не из догадок, а из декомпиляции стокового _media_driver_config
 * (ipcam, функция по адресу 0x30d99c). Там он такой:
 *
 *   FH_SYS_Init
 *   FH_VPSS_SetViAttr(&{width, height})      <- ровно два слова, см. ниже
 *   FH_VPSS_SetChnAttr(chn, &{w, h}) + OpenChn + SetVOMode   по каналам
 *   API_ISP_MemInit(width, height)
 *   API_ISP_SensorRegCb(0, sensor_if)
 *   API_ISP_SensorInit()
 *   [сброс сенсора по GPIO: 0 -> 10 мс -> 1]
 *   API_ISP_SetSensorFmt(0x203)
 *   API_ISP_Init()
 *   API_ISP_SensorKick()
 *
 * Важное, что дал тот же разбор: ISP и VPSS у стока работают на 1920x1080, а не на
 * 2560x1440. Константы 1920/1080 зашиты в ipcam для нашего sensor_id, а стоковые
 * venc_width0=2560x1440 — это апскейл на канале 2 VPSS. Сенсор cv2003 крупнее 1080p
 * не умеет: у него ровно четыре таблицы режимов, все 1080p.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>

#include "isp/isp_sensor_if.h"

/* ---------------------------------------------------------------- прототипы SDK */

extern int FH_SYS_Init_Pre(void);
extern int FH_SYS_Init(void);

/* FH_VPSS_SetViAttr берёт указатель на ДВА слова {width, height} — это не ISP_VI_ATTR_S.
 * Выяснено дважды: по коду libdsp (копирует только [r0] и [r0,#4] в буфер ioctl) и по
 * стоковому ipcam, который кладёт в стек ровно width и height из своей конфигурации
 * и передаёт адрес этой пары. */
struct vpss_vi_attr { uint32_t width, height; };
extern int FH_VPSS_SetViAttr(struct vpss_vi_attr *attr);
extern int FH_VPSS_Enable(int chn);

/* SetChnAttr: канал + пара {width, height}; libdsp складывает их в 12-байтовый буфер
 * _IORW('V',8,12) — подтверждено и разбором libdsp, и вызовом в ipcam. */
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

/* Наш драйвер сенсора (cv2003_sensor.c). */
extern struct isp_sensor_if *Sensor_Create(void);

/* ------------------------------------------------------------------- параметры */

/* Что отдаёт сенсор и на чём работает ISP. Это и есть настоящий кадр камеры. */
#define VI_WIDTH   1920
#define VI_HEIGHT  1080

/* Канал 0 — в размер сенсора. Канал 2 у стока апскейлит до 2560x1440; трогаем его
 * только если попросили, чтобы было видно, что «4 МП» — интерполяция. */
#define UP_WIDTH   2560
#define UP_HEIGHT  1440

/* Сброс сенсора: GPIO 13 (из стокового config, см. doc/stock-firmware.md → «Параметры железа»).
 * Работаем через sysfs, как это делает ipcam (он тоже не лезет в /dev/mem). */
#define SENSOR_RESET_GPIO  13

static int fails;

static void step(const char *what, int rc)
{
    if (rc == 0) {
        printf("  ok    %s\n", what);
    } else {
        printf("  СБОЙ  %s: rc=%d (0x%08x)\n", what, rc, (unsigned)rc);
        fails++;
    }
}

/* ------------------------------------------------------------- сброс по питанию */

static int gpio_write(int gpio, int value)
{
    char path[64];
    /* Имя как у стокового ipcam: /sys/class/gpio/GPIO<N>/value (не gpio<N>, см. doc/stock-firmware.md). */
    snprintf(path, sizeof path, "/sys/class/gpio/GPIO%d/value", gpio);

    int fd = open(path, O_WRONLY);
    if (fd < 0)
        return -1;
    int rc = write(fd, value ? "1" : "0", 1) == 1 ? 0 : -1;
    close(fd);
    return rc;
}

/*
 * Аппаратный сброс сенсора перед заливкой режима.
 *
 * Стоковый ipcam делает это прямо перед API_ISP_SetSensorFmt: gpio 0, usleep(10000),
 * gpio 1. Если GPIO недоступен (не экспортирован), это не повод останавливаться:
 * сенсор обычно отвечает и без сброса — мы уже читали с него Chip ID. Поэтому
 * предупреждаем и идём дальше, но говорим об этом вслух: при странной картинке
 * первое, на что надо смотреть, — прошёл ли сброс.
 */
static void sensor_reset(void)
{
    printf("\n== 2. Сброс сенсора (GPIO %d)\n", SENSOR_RESET_GPIO);

    if (gpio_write(SENSOR_RESET_GPIO, 0) != 0) {
        printf("  пропуск  GPIO %d недоступен — сброса не будет.\n"
               "           Экспортировать: echo %d > /sys/class/gpio/export\n",
               SENSOR_RESET_GPIO, SENSOR_RESET_GPIO);
        return;
    }
    usleep(10000);                       /* те же 10 мс, что и у стока */
    if (gpio_write(SENSOR_RESET_GPIO, 1) != 0) {
        printf("  СБОЙ  сенсор остался в сбросе: GPIO %d не вернулся в 1\n",
               SENSOR_RESET_GPIO);
        fails++;
        return;
    }
    usleep(10000);
    printf("  ok    сброс выполнен (0 -> 10 мс -> 1)\n");
}

/* ----------------------------------------------------------------- состояние ISP */

/* Печатает /proc/driver/isp — по нему видно, пошли ли кадры: там счётчики
 * PIC_START/PIC_END, частота кадров и версия сенсора. */
static void show_isp_proc(const char *when)
{
    printf("\n--- /proc/driver/isp (%s) ---\n", when);

    FILE *f = fopen("/proc/driver/isp", "r");
    if (!f) {
        printf("  не читается: загружен ли isp.ko?\n");
        return;
    }
    char line[256];
    while (fgets(line, sizeof line, f))
        printf("  %s", line);
    fclose(f);
}

/* Вытащить из /proc/driver/isp число по подписи. -1, если не нашлось. */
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

/* ------------------------------------------------------------------ сам пробник */

int main(int argc, char **argv)
{
    int do_upscale = 0, skip_vpss = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--upscale") == 0)
            do_upscale = 1;
        else if (strcmp(argv[i], "--no-vpss") == 0)
            skip_vpss = 1;          /* шаги 3-4 мимо: проверяем ISP отдельно (colorbar) */
        else
            fprintf(stderr, "неизвестный аргумент: %s\n", argv[i]);
    }

    setvbuf(stdout, NULL, _IONBF, 0);

    printf("== пробник захвата ST426-8M: сенсор cv2003 -> ISP -> VPSS\n");
    printf("   Вход: %ux%u (это всё, что умеет cv2003).%s\n", VI_WIDTH, VI_HEIGHT,
           do_upscale ? " Плюс апскейл-канал 2560x1440." : "");
    printf("   Ничего не пишет на карту; железо освобождается на выходе.\n");

    show_isp_proc("до запуска");

    /* 1. MPP. Init_Post здесь не зовём: он спотыкается на GET_SYS_SIZE (см. firstframe),
     * а для захвата он и не нужен — системная память нужна кодеру, не входу. */
    printf("\n== 1. Инициализация MPP\n");
    step("FH_SYS_Init_Pre", FH_SYS_Init_Pre());
    step("FH_SYS_Init",     FH_SYS_Init());
    if (fails) {
        printf("\nMPP не поднялся — дальше нет смысла. Проверить lsmod: vmm, isp, enc.\n");
        return 1;
    }

    /* 2. Сброс сенсора — до того, как ISP начнёт его настраивать. */
    sensor_reset();

    /* 3. Вход VPSS: какой кадр придёт от ISP. */
    /* Какие устройства MPP успела открыть libdsp: если VPSS-команды уходят в fd 0,
     * значит своё устройство она не открывала, и правка номера команды бесполезна. */
    {
        printf("\n-- открытые устройства после FH_SYS_Init --\n");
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

    printf("\n== 3. Вход VPSS\n");
    struct vpss_vi_attr vi = { .width = VI_WIDTH, .height = VI_HEIGHT };
    if (skip_vpss) {
        printf("   пропущено (--no-vpss): проверяем ISP отдельно\n");
    } else {
    step("FH_VPSS_SetViAttr", FH_VPSS_SetViAttr(&vi));
    step("FH_VPSS_Enable(0)", FH_VPSS_Enable(0));

    /* 4. Каналы VPSS. Канал 0 — один в один с сенсором; канал 2 — апскейл, как у стока.
     * SetVOMode у стока: 1 для обычных каналов, 5 для апскейл-канала. Что означают
     * эти режимы, вендор не пишет — берём стоковые значения как есть. */
    printf("\n== 4. Каналы VPSS\n");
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

    }   /* конец блока VPSS (--no-vpss) */

    /* 5. ISP и сенсор. Порядок строго стоковый: память -> драйвер -> предварительная
     * инициализация -> формат -> запуск ISP -> пуск потока с сенсора. */
    printf("\n== 5. ISP и сенсор\n");
    step("API_ISP_MemInit", API_ISP_MemInit(VI_WIDTH, VI_HEIGHT));

    struct isp_sensor_if *sensor = Sensor_Create();
    if (!sensor) {
        printf("  СБОЙ  Sensor_Create вернул NULL\n");
        return 1;
    }
    printf("  ok    драйвер сенсора: %s\n", sensor->name ? sensor->name : "(без имени)");

    step("API_ISP_SensorRegCb", API_ISP_SensorRegCb(0, sensor));
    step("API_ISP_SensorInit",  API_ISP_SensorInit());
    step("API_ISP_SetSensorFmt(FORMAT_1080P25)", API_ISP_SetSensorFmt(0x0203));
    step("API_ISP_Init",        API_ISP_Init());
    step("API_ISP_SensorKick",  API_ISP_SensorKick());

    if (fails) {
        printf("\nВход не поднялся. Смотреть dmesg: драйверы MPP пишут причину открытым\n"
               "текстом, включая имя поля и допустимый диапазон.\n");
        show_isp_proc("после сбоя");
        API_ISP_Exit();
        return 1;
    }

    /* 6. Пошли ли кадры. Это и есть ответ: до сих пор в /proc/driver/isp было
     * «Sensor FPS: 0/1» и нулевой счётчик PIC_START. */
    printf("\n== 6. Идут ли кадры\n");

    const char *key = "ISPP PIC_START Count";
    long before = isp_counter(key);
    printf("  счётчик кадров до ожидания: %ld\n", before);

    sleep(2);

    long after = isp_counter(key);
    printf("  счётчик кадров через 2 с:   %ld\n", after);

    if (before < 0 || after < 0) {
        printf("  не нашёл в /proc/driver/isp строку \"%s\" — проверьте глазами ниже\n", key);
    } else if (after > before) {
        printf("  ПОШЛИ: +%ld кадров за 2 с (~%.1f к/с). Захват работает.\n",
               after - before, (after - before) / 2.0);
    } else {
        printf("  кадров НЕТ: счётчик не растёт.\n");
        printf("  Куда смотреть: dmesg (ошибки MIPI/ISP), «Sensor FPS» ниже,\n"
               "  и прошёл ли сброс GPIO (шаг 2).\n");
        fails++;
    }

    show_isp_proc("после запуска");

    /* Прибираем за собой: ISP держит выделенную память и поток с сенсора. */
    printf("\n== 7. Остановка\n");
    step("API_ISP_Exit", API_ISP_Exit());

    printf("\n== итог: %s\n", fails ? "есть сбои, см. выше" : "кадры идут");
    return fails ? 1 : 0;
}
