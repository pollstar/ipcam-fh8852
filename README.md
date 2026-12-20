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

### Цепочка старта (осмотрено в live-shell, 2026-12-20)

`/init -> sbin/init` (busybox 1.26.2 init) → `/etc/inittab`:
`::sysinit:/etc/init.d/rcS` и `ttyS0::respawn:/bin/login`. Строка `::askfirst:-/bin/sh`
закомментирована, `getty` в rootfs нет, `login` — апплет busybox. Поэтому при штатной загрузке
на UART будет только `login:` с неизвестным паролем (обход — «Штатная загрузка с shell» ниже).
`/etc/init.d/rcS`:

1. `hostname IPCam`, `mount -a` по `/etc/fstab`: proc, sysfs и **tmpfs на `/dev`, `/tmp`, `/var`**.
2. `S01udev`: `udevd -d` + `udevstart` создают узлы в tmpfs-`/dev` (mdev не используется);
   `S03network`: только `lo`.
3. **`mount -t squashfs /dev/mtdblock2 /usr/app`** — appfs монтируется напрямую с mtdblock
   (без loop), номер 2 верен только при `mtdparts` из U-Boot (см. ниже).
4. `/usr/app/run.sh &` (см. «Запуск приложения»).

`/nfsroot` — пустой каталог (точка монтирования для отладки по NFS, в скриптах не используется).
В ядре есть `squashfs`, `jffs2`, `vfat`, `nfs`, `devpts`; `/proc/config.gz` нет.

> **Осторожно с `mtdparts` в live-shell.** Без `mtdparts=` в bootargs ядро берёт свою
> встроенную разметку: `bootstrap` 256K, `uboot-env` 64K, `uboot` 256K, `kernel` 4M,
> `rootfs` (обрезан до 0x370000), `app` (отключён). Тогда `mtdblock2` — это **не** appfs,
> а кусок с U-Boot. Чтобы работать с разделами (монтировать appfs/config, писать `debug`),
> нужно передавать в bootargs штатное
> `mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)`.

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
setenv bootargs mem=38400K console=ttyS0,115200 rdinit=/bin/sh mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)
sf probe 0
sf read 0xa1000000 0x40000 0x240000
bootm 0xa1000000
```

- Даёт root-shell **без пароля** и **без запуска приложения Tuya**.
- Нужен именно `rdinit=/bin/sh` — обычный `init=/bin/sh` не работает, потому что rootfs
  это initramfs (у него свой `/init -> sbin/init`).
- `mtdparts=` — штатная разметка; без неё ядро возьмёт свою и номера `mtdblockN` не совпадут
  (см. «Цепочка старта»). С ней проверено 2026-12-20: ядро пишет `5 cmdlinepart partitions
  found`, `/proc/mtd` — `mtd0 uboot 0x40000`, `mtd1 kernel 0x240000`, `mtd2 appfs 0x4f0000`,
  `mtd3 config 0x80000`, `mtd4 data 0x10000` (erasesize 64K); `mtdblock2` монтируется как
  squashfs, `mtdblock3` — как jffs2 (содержимое = `dump/config/`).
- `/proc` и `/sys` в таком shell не смонтированы (он стартует до rcS) — смонтировать вручную:
  `mount -t proc proc /proc; mount -t sysfs sys /sys`.
- `/dev` пустой по `mtd*`: udev не запущен, а `devtmpfs` в ядре нет (`No such device`).
  Узлы создавать руками: `mknod /dev/mtdblockN b 31 N`, `mknod /dev/mtdN c 90 $((2*N))`.
- В busybox initramfs нет `head` (и, вероятно, других апплетов) — не рассчитывать на полный набор.

### Штатная загрузка с shell (без пароля)

Initramfs живёт в RAM и доступен на запись, а `/bin/sh` при `rdinit=` — это PID 1. Значит, можно
загрузиться в rdinit-shell (bootargs как выше, с `mtdparts=`), поправить inittab в памяти и
передать управление штатному init:

```
sed -i 's|^ttyS0::respawn:/bin/login|ttyS0::respawn:-/bin/sh|' /etc/inittab
grep ttyS0 /etc/inittab
exec /sbin/init
```

Перед `exec` ничего не монтировать: дальше всё делает rcS (`mount -a`, udev, appfs, `run.sh`).
Загрузка идёт штатно, а на UART будет shell без пароля. Флеш не меняется: после перезагрузки
снова `login`.

Корень: `/bin`, `/sbin`, `/lib`, `/etc`, `/usr`, `/nfsroot`, `/init -> sbin/init`.
`/etc/passwd`: `root:x:0:0::/root:/bin/sh` (root не заблокирован). Хеш пароля root (SHA-512)
сохранён локально в `dump/shadow_root.txt`; по типовым паролям не подобран.
`telnetd -p 2360` поднимается приложением (нужен тот же пароль).

## Запуск приложения (`appfs`, `/usr/app`)

`run.sh` (точка входа после rcS):

1. Монтирует JFFS2 config (`mtdblock3`) в `/tmp/etc/config`, при порче форматирует.
   Затем `import_custom` (скрипт в `bin/`): распаковывает `/tmp/custom.tgz` и `/tmp/config.tgz`,
   если они есть, и копирует конфиги из `custom/config` в config. Ничего не запускает — как хук
   для своего скрипта не годится.
2. `driver/load_driver.sh`: `insmod` модулей Fullhan —
   `vmm` (mmz, резерв видеопамяти), `xbus_rpc` + `rtthread_arc.bin` (сопроцессор ARC),
   `media_process`, `isp`, `enc`, `jpeg`, `nna` (NPU), `motor` (PTZ). GPIO: сброс сенсора — 13, Wi-Fi — 47.
3. Сеть (`network.sh`), Wi-Fi (`insmod atbm603x_comb_wifi.ko`).
4. `telnetd -p 2360 &`, `system_wapper &` (копируется в `/tmp` и запускается **до** проверки `debug`,
   поэтому работает и в debug-режиме). Это фактически бэкдор, см. раздел «`system_wapper`» ниже.
   Сам `reboot` и `/dev/watchdog` он не импортирует.
5. **Если есть `/tmp/etc/config/debug` — выходит, приложение `ipcam` не запускается.**
   Это штатная точка входа: положив файл `debug` в раздел config, можно остановиться
   до вендорского приложения, оставив поднятыми драйверы, сеть и Wi-Fi.
6. Иначе распаковывает `ipcam.lzma` в `/tmp/ipcam` и запускает; после выхода — `reboot`.

### `system_wapper`: удалённое выполнение команд без аутентификации

Разобран дизассемблированием (`appfs/bin/system_wapper`, 9.5 КБ, uClibc, stripped).

- Слушает **UDP 6789 на всех интерфейсах** (`INADDR_ANY`, `SO_REUSEADDR`).
- Аутентификации, шифрования и проверки источника нет.
- Команду из пакета выполняет от **root** одним из двух способов:
  - `vfork` + `execl("/bin/sh", "sh", "-c", cmd)`, в ответ отправляет код возврата;
  - `popen(cmd, "r")`, в ответ отправляет вывод (до ~10 КБ).
- Может выполнять команду синхронно или в отдельном потоке. Ответ уходит на адрес отправителя.

Назначение вендора: «system() wrapper». Единственный клиент — вендорский `ipcam`:
он шлёт готовую строку шелла на `127.0.0.1:6789` (формат `"%s"`, строки клиента помечены
префиксом `wagent`), а `system_wapper` исполняет её от root. Так приложение размером
~6 МБ обходится без `fork` из своего процесса. Сам `ipcam` стучится только на loopback —
дыра не в клиенте, а в сервере: сокет привязан к `0.0.0.0`, поэтому ту же команду может
прислать любой узел сети (LAN или Wi-Fi) и получить root-шелл без пароля.

Что `ipcam` гоняет через wagent: настройка сети (`ifconfig`/`route`/DNS),
Wi-Fi STA и AP (`wpa_supplicant`/`wpa_cli`/`hostapd`/`udhcpd`, тюнинг `iwpriv`),
монтирование SD (`mount -t vfat /dev/mmcblk0p1`), tmpfs для www, обновление
(`mv ...;sync;rm -rf`), `reboot`, `drop_caches`.

Второй открытый вход: `telnetd -p 2360`, защищён только паролем root.

Решение для этого проекта: **от `ipcam` отказываемся, поднимаем своё приложение.**
Тогда у `system_wapper` не остаётся ни одного клиента, и он выкидывается целиком —
терять нечего. В своей точке входа (взамен вендорского `run.sh`):

- не копировать и не запускать `system_wapper` (убрать `cp .../system_wapper /tmp/`
  и `/tmp/system_wapper &`);
- убрать `telnetd -p 2360 &` (при нужде — свой telnet/dropbear с нормальной аутентификацией);
- все команды, которые `ipcam` слал через wagent, своё приложение вызывает напрямую
  (`system()`/`fork+exec` или прямо в скрипте) — прослойка не нужна.

На время отладки через текущий хук `debug` сервис всё ещё поднимается в стоковом `run.sh`
до выхода по `debug`, поэтому его стоит гасить руками: `killall system_wapper`.
В OpenIPC ни `system_wapper`, ни `telnetd :2360` нет.

Проверка с ПК, что порт закрыт: `nmap -sU -p 6789 <IP камеры>`.

### Файл `debug` (записан 2026-12-20)

Записан из rdinit-shell (см. «Доступ root»), остальное содержимое config не тронуто:

```
mkdir -p /tmp/etc/config
mount -t jffs2 /dev/mtdblock3 /tmp/etc/config
touch /tmp/etc/config/debug
sync; umount /tmp/etc/config
```

Важно: в config должен оставаться `.tag` — без него `run.sh` считает раздел испорченным
и делает `flash_erase /dev/mtd3` (теряются настройки Tuya/сети). Удалить хук — так же
смонтировать и `rm /tmp/etc/config/debug`.

### Watchdog

Драйвер `fh_wdt` встроен в ядро, устройство — `/dev/watchdog` (misc 10:130). Ядро его
само **не взводит** (в `rdinit`-shell камера не перезагружается). Открывает и кормит его
приложение `ipcam` (строки `open watchdog`, `feed watchdog`, `watchdog enabled, timeout=%d`).
Значит, при остановке до `ipcam` (файл `debug`) watchdog не активен; если же его открыть
самому — кормить записью в `/dev/watchdog` или закрывать с magic close (`V`).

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
  kx/                распакованный образ ядра (Image); initramfs встроен в него XZ-потоком
                     со смещения 4385200 (`tail -c +4385201 Image | xz -dc --single-stream | cpio -id`)
  shadow_root.txt    хеш пароля root (локально)
tools/             вспомогательные скрипты
logs/              логи UART
firmware/, sdk/    остатки прежнего плана под cv610 — не используются (в .gitignore)
```

## Чем работать дальше (под Fullhan, не HiSilicon)

- **Тулчейн**: rootfs на **uClibc 0.9.33.2** (классический, не uClibc-ng) (`/lib/libuClibc-0.9.33.2.so`,
  `ld-uClibc.so.0`), `libstdc++.so.6.0.22` (gcc 6.x), `libgcc_s`, `libatomic`.
  ABI — **ARMv7-A, hard-float (EABI5, VFPv4 + NEON)**, как у `ipcam`. Ядро собрано
  `gcc 6.5.0 (arm_multilib_uclibc_20200924)`. Для динамической линковки со стоковыми `.so`
  нужен arm-uclibc-gnueabihf тулчейн (gcc 6.x); для своих утилит (busybox, dropbear) проще
  статика (musl armhf) — от libc стока она не зависит.
- **SDK**: видеотракт — проприетарные модули Fullhan FH8852 (MPP Fullhan, не HiSilicon `ot_*`/`mpp`).
  API берётся из заголовков/библиотек Fullhan либо реверсом стоковых `.so` из `appfs`/initramfs.
- **Точка входа без сборки прошивки**: файл `debug` в разделе config останавливает загрузку
  до приложения Tuya — туда вешать свой автозапуск.
