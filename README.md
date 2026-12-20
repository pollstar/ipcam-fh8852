# Своё приложение на камере ST426-8M (Fullhan FH8852V201)

Рабочие заметки по камере ST426-8M. Прошивка — стоковая Tuya.

> **Важно:** SoC оказался **не** HiSilicon Hi3516CV610, как предполагалось вначале, а
> **Fullhan FH8852V201** (подтверждено по UART командой `chipinfo` в U-Boot, 2026-12-20).
> Весь прежний план под cv610 (defib, OpenIPC U-Boot `hisilicon`, buildroot `hi3516cv6xx`)
> **не применим**. Актуальные данные — ниже.

## Цель

Как в `~/openipc_v851se` (см. там `ROADMAP_SD.md` и `app/`): камера грузит **стоковое** ядро
и rootfs, но вместо вендорского приложения (Tuya `ipcam`) запускает наш код. Удалённый доступ,
свой root, сеть, дальше своё приложение (сенсор → H.264 → файлы и RTSP, страница управления).
Флеш по возможности не трогаем: встраиваемся через точку входа в доступном на запись разделе.

Порт OpenIPC целиком — **не цель**.

## Статус

| Этап | Что | Статус |
|---|---|---|
| 0 | Полный дамп флеша | ✅ сделано (`dump/full.bin`, 8 МБ, CRC32 `afa92601`) |
| 1 | Разбор стока: разделы, init, где запускается приложение, точки входа | ◑ в работе |
| 2 | Точка входа: хук в разделе config (`/tmp/etc/config/debug`), без приложения Tuya | ☐ |
| 3 | Свой код: busybox/сеть/доступ поверх стоковых `.ko` и драйверов | ☐ |
| 4 | Своё приложение: VI/ISP → VENC → файлы/RTSP на стоковых модулях Fullhan | ☐ |

## Железо

| Что | Значение |
|---|---|
| SoC | **Fullhan FH8852V201** (Cortex-A7 ARMv7, `chipinfo`: plat_id `0x20102801`, chip_id `0x8852a201`) |
| RAM | 64 МБ (DDR, чип 512 Мбит); ядру отдаётся `mem=38400K` |
| Flash | NOR **BY25Q64AS, 8 МБ** (SPI, `sf` в U-Boot) |
| Сенсор | **cv2003 (MIPI)** — по `config/custom/sensor.conf`. JX-F57 не подтвердился. В прошивке есть IQ-параметры и для gc2053/gc2063/gc2083 |
| Wi-Fi | AltoBeam **atbm603x** (USB, VID `7a`/PID `8890`), прошивка Ares_AX; Wi-Fi+BLE combo |
| Консоль | UART, 115200 8N1, `/dev/ttyUSB0` (пользователь в группе `dialout`) |

## Загрузка

- **BootROM → U-Boot 2010.06** (Fullhan, сборка 16.03.2026).
- `bootdelay=1`, autoboot **прерывается** нажатием пробела или Ctrl+C (в отличие от cv610).
- `bootcmd`: `bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000`.
- `bootupdate 3` при старте ищет на SD файлы `recovery.ini` и `WS03T.recovery` (заводской
  механизм обновления с карты — возможная точка входа). `product=WS03T`.
- Ядро **Linux 4.9.129**, gcc 6.5 uclibc, `Machine: FH8852V201`, uImage (ядро сжато xz).
- rootfs — **встроенный в ядро initramfs** (busybox). Отдельного раздела rootfs во флеше нет,
  поэтому `/etc/passwd` не ищется в дампе напрямую.

### Разметка флеша (`mtdparts`)

```
spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)
```

| Раздел | Смещение | Размер | Содержимое |
|---|---|---|---|
| uboot  | `0x000000` | 256K  | загрузчик Fullhan |
| kernel | `0x040000` | 2304K | uImage (Linux 4.9.129 + встроенный initramfs) |
| appfs  | `0x280000` | 5056K | SquashFS (xz), монтируется в `/usr/app` |
| config | `0x770000` | 512K  | JFFS2 (`mtdblock3`): настройки Tuya, сеть, PTZ |
| data   | `0x7f0000` | 64K   | почти пустой |

## Доступ root

Стоковый вход по UART неудобен: на `ttyS0` висит `/bin/login` (`IPCam login:`), но приложение
Tuya непрерывно спамит в консоль, а пароль root неизвестен (хеш см. ниже).

**Рабочий способ — загрузка в root-shell через U-Boot** (ничего не пишется во флеш, только env в RAM).
Прервать autoboot (пробел) и выполнить:

```
setenv bootargs mem=38400K console=ttyS0,115200 rdinit=/bin/sh
sf probe 0
sf read 0xa1000000 0x40000 0x240000
bootm 0xa1000000
```

- Даёт root-shell **без пароля** и **без запуска приложения Tuya**.
- Нужен именно `rdinit=/bin/sh` — обычный `init=/bin/sh` не работает, потому что rootfs
  это initramfs (у него свой `/init -> sbin/init`).
- `/proc` и `/sys` в таком shell не смонтированы (он стартует до rcS) — при необходимости
  смонтировать вручную.

Корень: `/bin`, `/sbin`, `/lib`, `/etc`, `/usr`, `/nfsroot`, `/init -> sbin/init`.
`/etc/passwd`: `root:x:0:0::/root:/bin/sh` (root не заблокирован). Хеш пароля root (SHA-512)
сохранён локально в `dump/shadow_root.txt`; по типовым паролям не подобран.
`telnetd -p 2360` поднимается приложением (нужен тот же пароль).

## Запуск приложения (`appfs`, `/usr/app`)

`run.sh` (точка входа после rcS):

1. Монтирует JFFS2 config (`mtdblock3`) в `/tmp/etc/config`, при порче форматирует.
2. `driver/load_driver.sh`: `insmod` модулей Fullhan —
   `vmm` (mmz, резерв видеопамяти), `xbus_rpc` + `rtthread_arc.bin` (сопроцессор ARC),
   `media_process`, `isp`, `enc`, `jpeg`, `nna` (NPU), `motor` (PTZ). GPIO: сброс сенсора — 13, Wi-Fi — 47.
3. Сеть (`network.sh`), Wi-Fi (`insmod atbm603x_comb_wifi.ko`).
4. `telnetd -p 2360 &`, `system_wapper &`.
5. **Если есть `/tmp/etc/config/debug` — выходит, приложение `ipcam` не запускается.**
   Это штатная точка входа: положив файл `debug` в раздел config, можно остановиться
   до вендорского приложения, оставив поднятыми драйверы, сеть и Wi-Fi.
6. Иначе распаковывает `ipcam.lzma` в `/tmp/ipcam` и запускает; после выхода — `reboot`.

## Дамп флеша на SD (как делалось)

Стоковый U-Boot прерывается и умеет `sf`, `mmc`, `fatload`, `fatwrite`. SD нужна с таблицей
разделов MBR и **FAT32** (exFAT U-Boot не читает). Прервать autoboot и:

```
sf probe 0
sf read 0xa1000000 0 0x800000
fatwrite mmc 0:1 0xa1000000 full.bin 0x800000
```

Проверка целостности: `crc32 0xa1000000 0x800000` до записи и `fatload` + `crc32` после —
значения должны совпасть (у текущего дампа `afa92601`).

Подготовка карты на ПК (стирает карту):

```bash
sudo parted -s /dev/sdX mklabel msdos mkpart primary fat32 1MiB 100%
sudo mkfs.vfat -F 32 -n DUMP /dev/sdX1
```

## Структура проекта

```
dump/              дампы и разбор (только локально, в git не входит)
  full.bin           полный образ флеша 8 МБ (CRC32 afa92601), SHA256SUMS
  mtd_*.bin          разделы (uboot/kernel/appfs/config/data)
  appfs/             распакованный SquashFS (/usr/app): run.sh, driver/, sensor/, wifi/, www/
  config/            распакованный JFFS2 (настройки)
  kx/                распакованный образ ядра (Image)
  shadow_root.txt    хеш пароля root (локально)
tools/             вспомогательные скрипты
logs/              логи UART
firmware/, sdk/    остатки прежнего плана под cv610 — не используются (в .gitignore)
```

## Чем работать дальше (под Fullhan, не HiSilicon)

- **Тулчейн**: ядро собрано gcc 6.5 с uclibc под ARMv7. Для своих бинарников — совместимый
  arm toolchain (uclibc или статическая сборка musl). Проверить libc стокового rootfs по `/lib`.
- **SDK**: видеотракт — проприетарные модули Fullhan FH8852 (MPP Fullhan, не HiSilicon `ot_*`/`mpp`).
  API берётся из заголовков/библиотек Fullhan либо реверсом стоковых `.so` из `appfs`/initramfs.
- **Точка входа без сборки прошивки**: файл `debug` в разделе config останавливает загрузку
  до приложения Tuya — туда вешать свой автозапуск.
