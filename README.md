# Своё приложение на камере ST426-8M (HiSilicon Hi3516CV610)

Рабочие заметки по камере на Hi3516CV610.

## Цель

Как в `~/openipc_v851se` (см. там `ROADMAP_SD.md` и `app/`): камера грузит **стоковое** ядро и rootfs,
но вместо вендорского приложения запускает наш код с SD-карты. Удалённый доступ по SSH, свой root-пользователь,
сеть, дальше своё приложение (сенсор → H.264 → файлы на SD и RTSP, страница управления).
Флеш почти не трогаем: только точка входа в доступном на запись разделе.

Порт OpenIPC целиком — **не цель**. `firmware/` (OpenIPC buildroot) нужен как источник тулчейна
(arm musl) для статических busybox/dropbear и как справочник по MPP gen 5 (`ot_*`) для cv6xx.

План (подробности появятся после дампа):

| Этап | Что | Статус |
|---|---|---|
| 0 | Полный дамп флеша (раздел «Дамп флеша на SD-карту» ниже) | ☐ блокер |
| 1 | Разбор стока: разделы, init-скрипты, где запускается вендорское приложение, что из `/mnt/sd` (или аналога) выполняется, libc, версия ядра и MPP | ☐ |
| 2 | Точка входа: хук в доступном на запись разделе (как `/config/debug.sh` на V851SE), без карты — сток | ☐ |
| 3 | Набор на SD: статические busybox, dropbear, пользователь uid 0, сеть | ☐ |
| 4 | Своё приложение на стоковых `.ko` и MPP: VI/ISP → VPSS → VENC → файлы/RTSP | ☐ |

Что проверить на стоке, по опыту V851SE: libc (musl/glibc/uclibc) и syscall `statx` в стоковом ядре,
вырезаны ли символы из `.so` (`mklibs`), пароль root и `/bin/login` на UART, кто держит watchdog.
Сенсор: по стоку найти `libsns_*.so`, его I2C-адрес и `.ini`/IQ-файлы для VI/ISP.

## Структура

```
firmware/          OpenIPC firmware (buildroot), клон upstream, в git не входит
sdk/u-boot/        OpenIPC U-Boot, ветка master: README и общий слой shared/ (recovery, env)
sdk/u-boot-hisilicon/  OpenIPC U-Boot, ветка openipc-hisilicon: исходники для cv610
uboot/release/     готовые boot-образы cv610 из релиза OpenIPC/u-boot `hisilicon` (+ SHA256SUMS)
docker/            образ сборки (Ubuntu 24.04)
tools/
  build.sh             сборка OpenIPC в Docker
  gen-dump-script.sh   генератор script.txt: флеш -> SD
  mksdcard.sh          подготовить SD-карту для дампа
  sd-read-dump.sh      считать дамп с карты на ПК
dump/              дампы камеры, только локально
logs/              логи сборки и UART
```

## Железо

| Что | Значение |
|---|---|
| SoC | HiSilicon Hi3516CV610 (Cortex-A7, семейство `hi3516cv6xx` в OpenIPC) |
| RAM | ? — зависит от исполнения чипа (см. таблицу DDR ниже) |
| Flash | ? — ждёт дампа |
| Сенсор | предположительно SOI (Jingxiang) JX-F57, не подтверждено. В OpenIPC для cv6xx драйвера нет, нужен стоковый `libsns_*.so` из дампа |
| Консоль | UART, 115200 8N1 |

## Сборка OpenIPC

Готовый тулчейн OpenIPC требует glibc ≥ 2.34, на хосте Ubuntu 20.04 (2.31). Поэтому сборка идёт в Docker
(образ `openipc-build:24.04`, тот же, что в проекте V851SE).

```bash
tools/build.sh                          # make BOARD=hi3516cv6xx_lite
tools/build.sh hi3516cv6xx_ultimate
tools/build.sh hi3516cv6xx_lite clean
```

Результат: `firmware/output/images/` (`uImage.hi3516cv6xx`, `rootfs.squashfs.hi3516cv6xx`, `firmware.bin.hi3516cv6xx` и т.п.).

## Дамп флеша на SD-карту

Стоковый U-Boot на CV610 обычно не прерывается (`bootshell = 0`). Поэтому OpenIPC U-Boot загружается
через BootROM по UART прямо в RAM, **флеш при этом не трогается**. Затем этот U-Boot сам выполняет
`script.txt` с SD-карты.

Почему это безопасно: в OpenIPC U-Boot (`sdk/u-boot/shared/common/openipc.c`, `openipc_helper`)
`script.txt` выполняется раньше любой записи во флеш (первый `env_save` идёт после). Скрипт в конце
зависает в `while true; do sleep 3600; done`, так что до записи дело не доходит. После `DONE` нужно
выключить питание.

### 1. Инструменты (ставятся один раз)

`defib` требует Python ≥ 3.11, а на хосте 3.8. Проще всего поставить через `uv`, он сам скачает нужный Python:

```bash
curl -LsSf https://astral.sh/uv/install.sh | sh
uv tool install git+https://github.com/OpenIPC/defib
defib list-chips | grep -i cv6
```

USB-UART и картридер нужно пробросить в VM (VirtualBox → Devices → USB). Порт — `/dev/ttyUSB0`
(пользователь уже в группе `dialout`).

### 2. Карта

```bash
lsblk -o NAME,SIZE,TRAN,RM,MODEL         # найти карту, например /dev/sdb
sudo tools/mksdcard.sh /dev/sdb          # СТИРАЕТ карту; спросит yes
```

Раскладка карты: FAT32 на 63 МиБ с `script.txt`, заголовок дампа в LBA `0x20000` (64 МиБ), образ флеша с LBA `0x20800` (65 МиБ).
Нужна карта ≥ 256 МБ.

### 3. Загрузка U-Boot в RAM и дамп

Карту вставить в камеру, питание выключено.

```bash
defib detect -p /dev/ttyUSB0                         # потом включить питание
defib burn -c hi3516cv610:<вариант> -f uboot/release/boot-hi3516cv610-<вариант>-nor.bin \
     -p /dev/ttyUSB0 -t 2>&1 | tee logs/uart-dump.log
# включить питание камеры, когда defib попросит
```

Флаг `-b` (Ctrl-C после загрузки) **не нужен**: нажатый Ctrl-C прерывает `cmp` в скрипте, и сверка куска считается ошибкой.

В терминале должно быть:

```
SF: Detected ... total 16 MiB
chunk 0 flash 0x00000000 sd 0x20800
crc32 for 42200000 ... 422fffff ==> xxxxxxxx
...
=== st426 flash dump: DONE, 0x01000000 bytes ===
```

После `DONE` **не нажимать Ctrl-C**: он выводит hush из `while`, и U-Boot пойдёт дальше
(при пустом env в `0x40000` запишет туда своё окружение). Просто выключить питание и вынуть карту в ПК:

```bash
sudo tools/sd-read-dump.sh /dev/sdb dump/flash_full.bin
```

Скрипт печатает crc32 каждого МиБ: они должны совпасть со строками `crc32 ... ==>` в `logs/uart-dump.log`.

### Вариант boot-образа (DDR)

Boot-образ CV610 подписан и содержит GSL с таблицей DDR под конкретное исполнение. Вариант определяется по маркировке чипа и памяти.
С неверной таблицей SPL пишет `The table is incorrect` или виснет после тренировки DDR. Это не опасно, потому что пишется только RAM:
выключить питание и попробовать другой вариант.

| Вариант | DDR | Корпус |
|---|---|---|
| `10b` | DDR2 64 МБ | QFN |
| `20s`, `20g` | DDR3 128 МБ | QFN |
| `00s-qfn128` | 00S на DDR3 128 МБ, QFN (таблица с H5SVX-50PSD-V2) | QFN |
| `00s`, `00g` | DDR3 512 МБ | BGA |

(`sdk/u-boot-hisilicon/build.sh`, `BOOTIMG_TABLE`.)

### Если с картой не выйдет

- `defib dump-flash -p /dev/ttyUSB0 -c hi3516cv610 -o dump/flash_full.bin`: читает флеш через уже загруженный U-Boot по UART (`md.b`), медленно (десятки минут на 16 МиБ).
- Тот же `dump-flash` с `--tftp <ip ПК>`, если есть Ethernet: секунды.
- Программатор CH341A на SOIC-8, 3,3 В.
