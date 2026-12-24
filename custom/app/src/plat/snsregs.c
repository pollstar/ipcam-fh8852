/*
 * snsregs.c — прочитать регистры сенсора cv2003 по I2C.
 *
 * Зачем. Приёмник MIPI не насчитывает высоту кадра (sf heigh = 0 против
 * 1080 у стока), при этом ширина верна и приём чистый. Настройка самого
 * приёмника геометрии не содержит вовсе (обе команды разобраны:
 * mipiCtrl_Init и mipiWrap_Init), значит число строк определяется тем,
 * что выдаёт сенсор. Проверить это можно только сравнением живых
 * регистров сенсора у нас и у стока.
 *
 * Только чтение, ничего не пишет: безопасно запускать поверх
 * работающего стока или пробника.
 *
 *   snsregs            — набор регистров геометрии и синхронизации
 *   snsregs 0x3020 16  — произвольный диапазон: начало и число регистров
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

#define SNS_BUS  "/dev/i2c-0"
#define SNS_ADDR 0x35

static int fd = -1;

static int reg_read(uint16_t addr, uint8_t *val)
{
	uint8_t a[2] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff) };
	struct i2c_msg m[2] = {
		{ .addr = SNS_ADDR, .flags = 0,        .len = 2, .buf = a   },
		{ .addr = SNS_ADDR, .flags = I2C_M_RD, .len = 1, .buf = val },
	};
	struct i2c_rdwr_ioctl_data d = { .msgs = m, .nmsgs = 2 };

	return ioctl(fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

/* Запись одного байта: адрес (2 байта, старший первым) и значение одним
 * сообщением. Нужна, чтобы менять выдержку и усиление на ЖИВОМ потоке и
 * сразу видеть отклик в кадре — перезапуск пробника сбрасывает весь ISP,
 * и тогда непонятно, что именно подействовало. */
static int reg_write(uint16_t addr, uint8_t val)
{
	uint8_t b[3] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xff), val };
	struct i2c_msg m = { .addr = SNS_ADDR, .flags = 0, .len = 3, .buf = b };
	struct i2c_rdwr_ioctl_data d = { .msgs = &m, .nmsgs = 1 };

	return ioctl(fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

/* Регистры, названные по разбору cv2003_sensor.c и стокового драйвера. */
struct named { uint16_t addr; const char *name; };
static const struct named want[] = {
	{ 0x3000, "режим/сброс"            },
	{ 0x3001, "режим"                  },
	{ 0x3020, "высота кадра, младшие"  },
	{ 0x3021, "высота кадра, старшие"  },
	{ 0x3022, "ширина строки, младшие" },
	{ 0x3023, "ширина строки, старшие" },
	{ 0x3024, "?"                      },
	{ 0x3025, "?"                      },
	{ 0x3026, "?"                      },
	{ 0x3027, "?"                      },
	{ 0x3140, "?"                      },
	{ 0x3141, "пуск потока"            },
	{ 0x3142, "?"                      },
	{ 0x3143, "?"                      },
};

int main(int argc, char **argv)
{
	unsigned i;

	fd = open(SNS_BUS, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "snsregs: %s: %s\n", SNS_BUS, strerror(errno));
		return 1;
	}
	if (ioctl(fd, I2C_SLAVE, SNS_ADDR) < 0) {
		fprintf(stderr, "snsregs: I2C_SLAVE: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	/* snsregs w <адрес> <значение> [<адрес> <значение> ...] — запись.
	 * Несколько пар за один запуск: выдержка лежит в трёх регистрах, и
	 * между ними не должно быть лишнего кадра. */
	if (argc > 3 && (argv[1][0] == 'w' || argv[1][0] == 'W')) {
		int rc = 0;
		for (i = 2; i + 1 < (unsigned)argc; i += 2) {
			uint16_t a = (uint16_t)strtoul(argv[i], NULL, 0);
			uint8_t v = (uint8_t)strtoul(argv[i + 1], NULL, 0);
			if (reg_write(a, v) == 0) {
				uint8_t back = 0;
				if (reg_read(a, &back) == 0)
					printf("  0x%04x <= 0x%02x  (читается 0x%02x)%s\n",
					       a, v, back,
					       back == v ? "" : "  <- НЕ СОВПАЛО");
				else
					printf("  0x%04x <= 0x%02x  (обратно не читается)\n", a, v);
			} else {
				printf("  0x%04x <= 0x%02x  ОШИБКА ЗАПИСИ\n", a, v);
				rc = 1;
			}
		}
		close(fd);
		return rc;
	}

	if (argc > 2) {
		uint16_t base = (uint16_t)strtoul(argv[1], NULL, 0);
		unsigned n = (unsigned)strtoul(argv[2], NULL, 0);

		for (i = 0; i < n; i++) {
			uint8_t v;
			if (reg_read(base + i, &v) == 0)
				printf("  0x%04x = 0x%02x\n", base + i, v);
			else
				printf("  0x%04x = ОШИБКА\n", base + i);
		}
		close(fd);
		return 0;
	}

	for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		uint8_t v;
		if (reg_read(want[i].addr, &v) == 0)
			printf("  0x%04x = 0x%02x   %s\n",
			       want[i].addr, v, want[i].name);
		else
			printf("  0x%04x = ОШИБКА  %s\n",
			       want[i].addr, want[i].name);
	}

	/* Высота хранится в ПОЛУСТРОКАХ: 15 бит, старшие в 0x3021. */
	{
		uint8_t hi = 0, lo = 0;
		if (reg_read(0x3021, &hi) == 0 && reg_read(0x3020, &lo) == 0) {
			unsigned half = ((unsigned)(hi & 0x7f) << 8) | lo;
			printf("\n  высота: %u полустрок = %u строк\n",
			       half, half / 2);
		}
	}

	close(fd);
	return 0;
}
