[English](stock-firmware.md) | **Русский**

# Стоковая прошивка и железо: справочник

Что известно о камерах ST426 и ST515 (Fullhan FH8852V201): загрузка, разделы, модули ядра, сенсор, моторы,
память, тулчейны. Получено из дампа флеша, консоли UART и разбора бинарников. С чего начать, что делает проект
и как его повторить — в [README](../README.ru.md) и [BUILD.md](../BUILD.ru.md).

`dump/` в тексте — дамп вашей камеры на вашем ПК. В репозиторий он не входит.

- [Загрузка](#загрузка): U-Boot, разделы, развилка `bootcmd`, запись env
- [Доступ root](#доступ-root)
- [Запуск приложения](#запуск-приложения-appfs-usrapp): `run.sh`, `system_wapper`, watchdog
- [Стоковые модули ядра](#стоковые-модули-ядра-appfsdriver): моторы, карта памяти, сенсор
- [Параметры железа из стокового `config`](#параметры-железа-из-стокового-config)
- [Чего нет в стоковом busybox](#чего-нет-в-стоковом-busybox)
- [Тулчейны и ABI](#тулчейны-и-abi)
- [Прежний способ: файл `debug` и хук `config/init`](#прежний-способ-файл-debug-и-хук-configinit)

Устройство стокового приложения — [stock-architecture.md](../custom/app/doc/stock-architecture.ru.md),
интерфейсы драйверов — [fullhan-api.md](../custom/app/doc/fullhan-api.ru.md).

## Загрузка

- **BootROM → U-Boot 2010.06** (Fullhan, сборка 16.03.2026).
- `bootdelay=1`, autoboot **прерывается** нажатием пробела или Ctrl+C (в отличие от cv610).
- `bootcmd` проекта: `fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000; bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000`.
  Стоковый был `bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000`
  (он сохранён в `dump/mtd_uboot.bin` для отката). Развилка «карта → своё, нет карты → сток»
  работает сама — см. «Развилка `bootcmd`» ниже.
- `bootupdate 3` при старте ищет на SD файлы `recovery.ini` и `WS03T.recovery`. `product=WS03T`.
  **Разобран по дампу U-Boot** (Ghidra, база `0xa07f7800`, функция `bootupdate` @ `0xa0808d98`,
  SD-ветка @ `0xa0808a24`; разбор — `custom/app/doc/disasm/c/uboot_*.c`, вне git). Это **НЕ
  загрузчик с карты, а прошивальщик NOR-флеша**. Итог для нашей задачи — см. ниже «Загрузка
  с карты: почему нельзя».
- Ядро **Linux 4.9.129**, gcc 6.5 uclibc, `Machine: FH8852V201`, uImage (ядро сжато xz).
- rootfs — **встроенный в ядро initramfs** (busybox). Отдельного раздела rootfs во флеше нет,
  поэтому `/etc/passwd` не ищется в дампе напрямую.

### Цепочка старта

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

### Загрузка с карты через BootROM/`bootupdate` — почему НЕ так (разбор)

Проверялась идея «сделать карту загрузочной на уровне BootROM/прошивальщика». Так **нельзя** —
разбор ниже. Рабочее разделение «карта → своё» сделано иначе, через U-Boot env (`bootcmd`) —
см. «Развилка `bootcmd`» ниже.

**1. BootROM грузит только из NOR-флеша.** На UART при старте: `ROM: Use nor flash`. BootROM
аппаратно (strap-пины чипа, заданы на производстве) читает первичный загрузчик из SPI-NOR по
фиксированному адресу и на SD за ним не смотрит. Перенести сам U-Boot на карту и стартовать с
неё нельзя — это не настраивается, и дамп BootROM тут не помог бы (менять его мы не можем).

**2. `bootupdate 3` — это прошивальщик флеша, а не загрузчик с карты.** Разобран по дампу
(`dump/mtd_uboot.bin`, Ghidra, база `0xa07f7800`). Аргумент `3` — битовая маска: бит 0 —
сетевое обновление (TFTP/BOOTP), бит 1 — обновление с SD. SD-ветка (`bootupdate` @ `0xa0808d98`
→ `FUN_a0808a24` @ `0xa0808a24`):

- берёт env `product` (=`WS03T`), ищет на SD (FAT, mmc 0:1 или 0:2) файл `WS03T.recovery`
  (ручной) или `WS03T.recovery.auto` (авто) и `recovery.ini` с ключами `config=1`/`custom=1`;
- образ начинается заголовком **`HUFH`** (0x220 байт): сигнатура, имя продукта, строка `flash`,
  строка `uboot`, длина, CRC, затем тело под XOR-ключом (16 байт @ `0xa0826d19`);
- проверив CRC (`file check sum is invalid`), **стирает и переписывает разделы NOR-флеша**:
  `FUN_a0808184` = flash erase, `FUN_a0808904` = flash write блоками 64K через vtable
  SPI-флеша (`+0x14` write, `+0x18` erase). Разделы — те, что указаны в `recovery.ini`.

То есть механизм **пишет во флеш и перезагружается** (`reset` в конце при успехе), а не грузит
ядро с карты в RAM. Использовать его для «загрузки своего с карты» нельзя: он заменил бы сток
во флеше насовсем (и это запись в флеш — риск кирпича), а не дал бы временный режим «с картой».

**Проверено экспериментом.** Гипотеза «`Use nor flash` — это итог ненахождения
на карте, подсунем карту с 2BL — пойдёт с неё» опровергнута на живом железе. 2BL-образ
(`dump/mtd_uboot.bin`, заголовок `2BL*OABD`) записан RAW в начало отдельной SD (`dd ... seek=0`),
карта вставлена в камеру. На UART BootROM **сразу** печатает `ROM: Use nor flash` и грузит U-Boot
из NOR, карту игнорируя (U-Boot её потом видит: `SD: Ver:2.0 ... 125GB`). То есть BootROM на SD
за первичным загрузчиком не смотрит вовсе; выбор источника жёсткий (strap/mask-ROM). Путь
«загрузочная карта» закрыт. Флеш и рабочая карта при тесте не затронуты.

**Вывод.** Ни BootROM, ни `bootupdate`, ни 2BL-карта не дают «грузиться с карты». Настоящее
разделение «карта → своё, нет карты → сток» достижимо только через **U-Boot env (`bootcmd`)** —
развилка там, до ядра, где сток и своё не сталкиваются.

### Раскладка U-Boot env (разобрана по дампу)

- **env-раздел: 4 КБ (`0x1000`) по смещению `0x3f000`** внутри раздела `uboot` (не 64K @ 0x40000 —
  та «uboot-env» из встроенной разметки ЯДРА; реальный `CONFIG_ENV_*` U-Boot иной). CRC сходится
  именно на размере 0x1000 (`zlib.crc32` данных после 4-байтного заголовка).
- Формат: `[crc32 LE, 4 байта][key=value\0 key=value\0 ... \0\0][0xff-паддинг до 4K]`.
- Правка env = пересчитать CRC и записать блок 4K на `0x3f000`. Отрабатывать в RAM через
  `setenv`/`run` по UART (флеш не трогая), но финальная запись — **НЕ `saveenv`** (он на этом
  флеше молча не пишет), а `flashcp` из Linux — см. «Запись env во флеш» ниже.
- Стоковый env:
  - `bootcmd=bootupdate 3;sf probe 0;sf read 0xa1000000 0x40000 0x240000;bootm 0xa1000000`
  - `bootargs=mem=38400K console=ttyS0,115200 quiet mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)`
  - `bootdelay=1`, `product=WS03T`, сетевые (`ethaddr`/`ipaddr`/`serverip`), `phymode=RMII`.

Разборы: `custom/app/doc/disasm/c/uboot_bootupdate_annotated.c`, `uboot_sd_recovery.c` (вне git).

### Развилка `bootcmd`: карта → своё, нет карты → сток

Механизм доведён до рабочего и записан во флеш. После reboot U-Boot сам читает наш `bootcmd`
из env → `boot.scr` с карты → наш initramfs → наше окружение (без стокового ipcam и вендорских
дыр). Без карты `fatload boot.scr` сбоит и цепочка уходит в чистый сток. Проверено по SSH:
с картой — `ipcam`/`system_wapper`/`telnetd` НЕ запущены, `appfs` не смонтирован, `cmdline` без
`quiet` (= загрузка через наш `boot.scr`), работают наш dropbear:22 и httpd:80.

Собранный `boot.scr` (в КОРНЕ карты, исходник — `custom/boot/boot.cmd`):

```
echo '=== ST426 boot.scr: karta -> svoe ==='
setenv bootargs 'mem=38400K console=ttyS0,115200 mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)'
sf probe 0
sf read 0xa1000000 0x40000 0x240000
fatload mmc 0:1 0xa2000000 uRamdisk_prod
bootm 0xa1000000 0xa2000000
```

**ВАЖНО по формату `boot.scr`:** этот U-Boot **НЕ понимает `#`-комментарии** в скрипте
(`Unknown command '#'` прерывает `source`) — в `boot.cmd` комментариев быть не должно. И `&&`
не поддерживается (простой парсер) — только `;`.

**Образ для ветки «своё» — `uRamdisk_prod`** (на карте). Стоковое ядро из NOR + внешний
initramfs с карты. Собран из снятого стокового rootfs + подменённый `/etc/init.d/rcS`
(монтирует карту и запускает `custom/start.sh` вместо стокового `run.sh`/`ipcam`; `/init`
оставлен стоковым busybox, поэтому inittab с `login` на ttyS0 жив). Критично: initramfs
сжимать **xz со словарём 1MiB** (`xz --check=crc32 --lzma2=preset=9e,dict=1MiB`), затем
`mkimage -A arm -O linux -T ramdisk -C none`. Ядро этого образа **без CONFIG_RD_GZIP**
(gzip → `compression method gzip not configured`), а большой словарь xz → `XZ decompressor
ran out of memory` + panic. Всё это делает
[custom/boot/build.sh](../custom/boot/build.sh).

Что выяснено про парсер этого U-Boot:

- приглашение — `U-Boot> `; autoboot прерывается клавишей в окне `bootdelay=1` (нужен рабочий TX!);
- `U-Boot` простой (НЕ hush): **нет `if/then`, нет `&&`, не раскрывается `$?`**; команды — через `;`;
- **сбой команды НЕ прерывает цепочку `;`** — следующая всё равно выполняется (проверено: `fatload`
  несуществующего файла → дальше `echo` отработал);
- `fatls mmc 0:1` и `fatload mmc 0:1 <addr> <файл>` читают нашу карту (FAT p1) — работает;
- `source <addr>` по невалидному образу безопасно сбоит (`Wrong image format`) и идёт дальше;
- `mmcinfo`: карта видна как `FH_MMC`, SD 2.0, 125 GB.

Отсюда рабочая конструкция (НЕ использует `if`/`&&`, опирается на «сбой не рвёт цепочку»):

```
bootsd = fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000
bootcmd = run bootsd; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000
```

- **карта с `boot.scr`**: `fatload` ок → `source` исполняет скрипт → он грузит своё ядро (`bootm`),
  и управление в сток НЕ возвращается;
- **нет карты / нет `boot.scr`**: `fatload` сбоит, `source` по мусору сбоит, цепочка доходит до
  стокового `sf read`+`bootm` → **чистый сток**.

Проверено прямым прогоном `run bc` без `boot.scr`: `Unable to read "boot.scr"` → `Wrong image
format` → `## Booting kernel ... Starting kernel` — ушло в сток, как и задумано.

`boot.scr` собирается на хосте: `mkimage -A arm -O linux -T script -C none -a 0 -e 0 -d boot.cmd boot.scr`
(нужен `u-boot-tools`).

### Запись env во флеш: защита — в коде U-Boot, не аппаратный WP#

`saveenv` из U-Boot **молча не работает**: печатает `Saving Environment... Erasing SPI flash...`
и возвращает приглашение, но ничего не пишет (U-Boot 2010 не проверяет код возврата erase).
`sf erase` падает с `SPI flash erase failed` на **любом** адресе; `sf protect off` пишет
статусный регистр (`cmd:0x1, val:0x0`), но erase всё равно не идёт. Поначалу похоже на
аппаратный WP#-пин.

**На деле WP# НЕ активен.** Если бы он был — не писались бы `config`/`appfs` из Linux, а они
пишутся (jffs2 config монтируется rw, запись проверена; `appfs`/`config` менялись между дампами).
Значит защита — **в коде U-Boot** (команда `sf` с `SW:WR, HW:RO`), а не в железе. Из рабочего
Linux раздел `uboot` (`mtd0`) пишется штатно через mtd.

**Как записан наш `bootcmd`** (из Linux, НЕ `saveenv`):

1. снять `mtd0` (`base64 /dev/mtd0` по SSH, dropbear без scp);
2. в копии заменить env-блок `@0x3f000` (4K): тело `key=value\0...\0\0` + `0xff`-добивка,
   пересчитать CRC32 (LE, zlib) по телу, положить в первые 4 байта. Всё вне env-блока — байт-в-байт
   как было (env делит 64K-блок `0x30000` с кодом U-Boot, но перезаписывается тем же содержимым);
3. залить на камеру и `flashcp -v mtd0_newenv.bin /dev/mtd0` — erase+write+verify, md5 сверить.

⚠️ `sf probe 0 0 0` (с аргументами режима) **вешает U-Boot намертво** — только `sf probe 0`.

**Откат** к стоковой загрузке: `flashcp` обратно `dump/mtd_uboot.bin` (стоковый env), либо
весь флеш программатором из полного дампа.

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
  (см. «Цепочка старта»). С ней ядро пишет `5 cmdlinepart partitions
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
есть в initramfs; по типовым паролям не подобран.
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
   поэтому работает и в debug-режиме). Это служебный хук вендора для тестового доступа, см. раздел «`system_wapper`» ниже.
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

В своей загрузке с карты ни того, ни другого нет: стоковый `run.sh` не выполняется.

Проверка с ПК, что порт закрыт: `nmap -sU -p 6789 <IP камеры>`.

### Watchdog

Драйвер `fh_wdt` встроен в ядро, устройство — `/dev/watchdog` (misc 10:130). Ядро его
само **не взводит** (в `rdinit`-shell камера не перезагружается). Открывает и кормит его
приложение `ipcam` (строки `open watchdog`, `feed watchdog`, `watchdog enabled, timeout=%d`).
Значит, при остановке до `ipcam` (файл `debug`) watchdog не активен; если же его открыть
самому — кормить записью в `/dev/watchdog` или закрывать с magic close (`V`).

В своей загрузке таймер взводит и кормит `bin/wdog` ([`wdog.c`](../custom/app/src/plat/wdog.c)), зависшая камера
сбрасывается за ~35 с. Снять на ходу — `kill -INT $(pidof wdog)`, не взводить — файл `custom/etc/wdog.off`
на карте. После `kill -9` камера сбросится.

## Стоковые модули ядра (`appfs/driver/`)

Все `.ko` собраны под **Linux 4.9.129, `preempt mod_unload ARMv7 p2v8`** — vermagic должен
совпадать байт в байт, своё ядро этой же версии и с той же конфигурацией, иначе `insmod`
откажет. Лицензии: `vmm`, `xbus_rpc`, `motor` — GPL; `media_process`, `isp`, `enc`, `jpeg`,
`nna`, `bgm` — **Proprietary** (исходников не будет, только готовые бинарники + их API через
`libmpp`-аналог Fullhan).

Порядок загрузки задан в `driver/load_driver.sh` и
обусловлен зависимостями (`depends=` из `.modinfo`):

```
vmm            depends=            — первый: резервирует видеопамять
  GPIO 13 ← 0  (сброс сенсора, удерживается)
  GPIO 47 ← 1  (сброс Wi-Fi)
xbus_rpc       depends=            — поднимает сопроцессор ARC, грузит в него rtthread_arc.bin
  GPIO 13 ← 1  (сенсор выведен из сброса)
  GPIO 47 ← 0  (Wi-Fi выведен из сброса)
media_process  depends=xbus_rpc    — ядро MPP; от него зависят все остальные
isp            depends=media_process
enc            depends=media_process
jpeg           depends=media_process
nna            depends=media_process
motor          depends=
```

Сброс сенсора разведён вокруг `xbus_rpc` намеренно: GPIO 13 держится в 0, пока поднимается
ARC-сопроцессор, и отпускается только после — к моменту инициализации ISP сенсор уже вышел
из сброса и успел стабилизировать тактирование.

### Назначение и параметры

| Модуль | Узел / интерфейс | Назначение | Параметры загрузки |
|---|---|---|---|
| `vmm.ko` | `/dev/vmm_userdev`, `/dev/vmm_map`, proc-запись `mmz` | **M**edia **M**emory **Z**one: непрерывная физическая память под кадры/потоки, вне управления ядром. Экспортирует `fh_mmb_alloc`/`fh_mmb_free`, `mmz_map`, `mmz_flush_dcache_*` | **`mmz=anonymous,0,0xA2580000,26624K anony=1`**. Формат (из `.modinfo`): `vmm=name,0,start,size,type,eqsize:[others]`. Есть ещё необъявленный в скрипте `checkaddr:int` |
| `xbus_rpc.ko` | `/dev/rtxbus` | Загрузчик и RPC-транспорт для **второго ядра — ARC** (`rtthread_arc.bin`, RT-Thread, «softcore V1.1.1 17.0.3(build 009)»). Шина команд ARM↔ARC через прерывания (`fh_pmu_arxc_kickoff`, `xbus_irq`, `xbus_intr_register_cb`) | **`fn=rtthread_arc.bin fa=0xbff80000`** (`fn` — имя файла, `fa` — адрес загрузки). Также поддерживает `timeout:uint`, `checkcrc:uint` (проверка CRC32 прошивки), `policy:uint` (политика загрузки), `rx_thread_prio:uint` |
| `media_process.ko` | `/dev/media_process` | Ядро медиа-подсистемы (MPP). Общие службы для всех: тактирование (`fh_clk_*`), выделение памяти (`media_malloc`), регистрация объектов (`media_object_register`), раздача IRQ (`media_get_irq_offset`), rate control энкодера (`fh_fw_rc_*`), chip-id (`fh_get_chip_info`), AES. **От него зависят isp/enc/jpeg/nna/bgm** | нет |
| `isp.ko` | `/dev/isp`, `/proc/driver/isp`, `/proc/driver/vpu`, `/proc/driver/pinctrl`, `/proc/driver/pwm`, `/proc/driver/clock` | ISP + приём с MIPI CSI (`mipi_proc_help`) + VPU. Тракт от сенсора до YUV: автоэкспозиция/баланс белого, статистика (`ispfb_get_stat`), recovery по сбою (`isp_driver_reset_*`, `isp_driver_recover_hw_reg`) | `vpu_mode:string` (не задаётся при insmod; команды — через `/proc/driver/vpu`, `echo help`) |
| `enc.ko` | `/dev/enc`, `/proc/driver/enc` | Видеоэнкодер H.264/H.265 (`ENC_CORE`, `fh_register_hevc_callback`, VEU, `fh_rc_*` — rate control, GOP, QP) | `enc_mode:string` (аналогично — через proc) |
| `jpeg.ko` | `/dev/jpeg`, `/proc/driver/jpeg` | Аппаратный JPEG-энкодер (снапшоты, превью) | `jpeg_mode:string` |
| `nna.ko` | `/dev/nna` | **N**eural **N**etwork **A**ccelerator (NPU). Исполняет `model/persondet.nbg` — детектор человека в собственном формате Fullhan (не VeriSilicon NBG) | `nna_mode:string` |
| `motor.ko` | `/dev/motor-0` (pan), `/dev/motor-1` (tilt) | Шаговые двигатели PTZ. Управляется ioctl'ами (см. ниже). GPL, `author=wangyx@fullhan.com` | нет |
| `bgm.ko` | `/dev/bgm` | **B**ack**g**round **M**odeling: сравнение кадра с опорным для детекции движения. Гауссовы смеси (`bgm_*GauAttr`) в коде есть, но в FH8852V201 выключены по версии блока. **Стоком не загружается** — `load_driver.sh` его не трогает, хотя `ipcam` его ищет (`check_bgm_device`, API `FH_BGM_ADV_*`) и, не найдя, работает без него | `bgm_mode:string` |

#### PTZ: драйвер `motor.ko`

Декомпилирован целиком (`custom/tools/ghidra_decomp.sh dump/appfs/driver/motor.ko`), числа `ipcam` —
из `p_ptz_init` и соседних функций.

| ioctl | Данные | Что делает |
|---|---|---|
| `0x40106da1` SET_GPIO | 4 × int | выводы обмоток, порядок — порядок фаз |
| `0x40106da3` SET_DRV_CONFIG | enable, reverse, период нс, шаги | начать ход; `enable=0` — остановить. Период 100000..10000000 |
| `0x80046da5` GET_IS_MOVING | int | 1 — едет |
| `0x40046da6` SET_MAX_STEP | int | верхний предел счётчика; **пока не задан, он 0, и вверх мотор не едет** |
| `0x80046da7` / `0x40046da9` | int | прочитать / задать счётчик положения |
| `0x40046da8` CALL_POS | int | ехать в положение |

- **Выводы:** pan — GPIO **38, 37, 42, 41**; tilt — GPIO **0, 1, 2, 3**.
- **Скорость:** период = 6.5 мс − 0.5 мс × скорость. Стоковые 9 и 6 — это 2 мс (pan) и 3.5 мс (tilt);
  хоминг сток делает на 1.5 мс, быстрее не ездит.
- Ход асинхронный, по таймеру ядра; дойдя, драйвер сам обесточивает обмотки. Счётчик живёт в ядре и
  переживает перезапуск приложения. Концевиков нет.
- Направления у нормально стоящей камеры: счётчик pan растёт вправо, tilt — вверх.
- Текстовый `write()` тоже есть, но им одним не обойтись: предел через него не задать. Его формат —
  `22,g1,g2,g3,g4` (выводы; 22 здесь — код команды, а не GPIO) и `0,enable,reverse,шаги,период`.
- **Пока мотор крутится, теряется до 40 % кадров** (пропуски до 0.17 с), после остановки сразу снова 25 к/с.
  Похоже на помехи от моторов на MIPI; причина не доказана.

Реализация: [`hal_ptz.c`](../custom/app/src/hal/hal_ptz.c), пробник без `vrec` — `ptzprobe`
([`ptzprobe.c`](../custom/app/src/plat/ptzprobe.c)). Команды и пресеты — `ptz` в HTTP API и стрелки на странице.
Если камера стоит вверх ногами, в `vrec.conf` нужен `rotate=1`: он поворачивает картинку на 180° и меняет
направления обеих осей. Переключатель на странице применяет его на ходу, без перезапуска `vrec` (`hal_vi_rotate`);
вместе с другими настройками — с перезапуском, как раньше.

### Карта памяти (сходится с `mem=38400K` в bootargs)

```
0xA0000000  ─┬─ начало DDR
             │   ядро: mem=38400K (37.5 МиБ)
0xA2580000  ─┼─ mmz: anonymous, 26624K (26 МиБ)       ← параметр vmm.ko
0xA3F80000  ─┼─ (хвост ~0.5 МиБ)
0xA4000000  ─┴─ конец 64 МиБ
0xBFF80000      адрес загрузки прошивки ARC (fa=)     ← отдельное окно, не в этих 64 МиБ
```

То есть `0xA2580000` — ровно граница `mem=38400K`: видеопамять начинается там, где
заканчивается память ядра. **При смене `mem=` в bootargs обязательно пересчитать `mmz=`**,
иначе либо наложение на ядро, либо потеря памяти.

### Сенсор

`appfs/sensor/` содержит MIPI-профили (`*_mipi_attr.hex`, плюс `_night_` и `_whitelight_`
варианты) на четыре сенсора: **cv2003**, gc2053, gc2063, gc2083 — один appfs на несколько
ревизий платы. Отдельных `libsns*.so` нет: драйверы сенсоров **статически влинкованы в
`ipcam`** (`cv2003_mipi_sensor_if`, `gc2053_mipi_sensor_if`, …), строка версии —
`cv2003 20231011 1lane` (MIPI, одна линия). Сброс — GPIO 13, шина — `/dev/i2c-0`.

#### Доступ по I2C

Драйвер — обычный Linux `i2c-dev`, без своих ioctl. `SensorDevice_Init(addr, mode)`:
`open("/dev/i2c-0", O_RDWR)` → `ioctl(I2C_TENBIT=0x0704, 0)` → `ioctl(I2C_SLAVE=0x0706, addr)`.
Обмен — через `ioctl(I2C_RDWR=0x0707)` двумя сообщениями (write reg → read data).

| Параметр | Значение |
|---|---|
| Шина | `/dev/i2c-0` |
| Адрес (7 бит) | **0x35**, запасной **0x36** (в прошивке лежат 8-битные `0x6a`/`0x6c`, код делит на 2) |
| Ширина регистра | **16 бит**, старший байт первым |
| Ширина данных | **8 бит** |
| Reset | GPIO 13 (low → пауза → high, см. `load_driver.sh`) |

`mode` в `SensorDevice_Init` кодирует ширины: 0 = reg 8/data 8, 1 = reg 8/data 16,
**2 = reg 16/data 8** (режим cv2003), 3 = reg 16/data 16; при `mode > 3` вместо I2C
используется `/dev/spi1`. Запись в режиме 2 — одна посылка из 3 байт:
`[reg_hi, reg_lo, data]`.

**Детекция (`FHAdv_MS_sensor_ProbeAndCreate`).** Порядок перебора в таблице
`@0x5b48d0`: `CV2003_MIPI` → `GC2083_MIPI` → `GC2063_MIPI` → `GC2053_MIPI`.
Для cv2003 проба идёт по обоим адресам (0x35, затем 0x36) и сверяет два ID-регистра:

```
reg 0x307a  ==  0x02  или  0x20     (pid1)
reg 0x3138  ==  0x03                (pid2)
```

Отладочный вывод стока — `addr=0x%x,pid1=%x,pid2=%x`. Проверить вручную из shell
(после `insmod` драйверов и снятия reset) можно так:

```sh
i2cget -y 0 0x35 0x307a w   # если есть i2c-tools; иначе — своя утилита на I2C_RDWR
```

#### Последовательность инициализации

Таблицы регистров влинкованы в `ipcam` как `Sensor_Cfg_CV2003_MIPI_1080P{15,20,25,30}`
(по 208 байт = **52 пары** `{u16 reg, u16 val}`, последняя пара `{0x3000, 0x00}` —
останов/запуск стрима). Таблица режимов — `@0x5b8fb0`, шаг 20 байт:
id `0x201…0x204`, число регистров 52, указатель на таблицу, указатель на геометрию.

| Режим | id | Разрешение | VTS (рег. 0x3021:0x3020) | 0x3025:0x3024 |
|---|---|---|---|---|
| 1080P15 | 0x201 | 1920×1080@15 | 2250 | 960 |
| 1080P20 | 0x202 | 1920×1080@20 | 2250 | 720 |
| 1080P25 | 0x203 | 1920×1080@25 | 2700 | 720 |
| 1080P30 | 0x204 | 1920×1080@30 | 2250 | 720 |

Геометрия хранится в полустроках: поле структуры (1125 для 15/20/30 fps, 1350 для 25)
ровно вдвое меньше значения в регистрах — сходится, таблицы прочитаны верно.
Режимы отличаются лишь 16 регистрами из 56 уникальных; остальные 40 совпадают во всех
четырёх таблицах. Различия: 0x3020/0x3021 (VTS), 0x3024/0x3025, 0x3030/0x3031, 0x3908,
плюс пара 15/20 fps использует блок 0x303c–0x303f и 0x301c, а пара 25/30 fps — 0x3034–0x3037
(одинаковые значения внутри каждой пары). 1080P25 и 1080P30 различаются **только** VTS
(0x3020/0x3021), 1080P15 и 1080P20 — только 0x3024/0x3025.

Полные дампы всех четырёх таблиц выгружены в
[custom/sensor/cv2003_regs.txt](../custom/sensor/cv2003_regs.txt).

#### Доказательство: стоковая прошивка сама называет сенсор

Снято из стокового `ipcam` при загрузке на живой камере — прошивка печатает, какой
сенсор она пробует и опознаёт:

```
try read sensor cv2003_mipi
try sensor CV2003_MIPI
addr=0x6a,pid1=2,pid2=3
ADV_ISP version:        V1.1.1 17.0.0(build 000)(g22deac8), build: 2022-12-16
detected sensor cv2003_mipi
...
addr=0x6a,pid1=2,pid2=3
cv2003 20231011 1lane
mipi version:           V1.1.1 17.0.0(build 000)(gc4201ac)
@@@@@@set format 0x203
```

- `detected sensor cv2003_mipi` — прошивка опознаёт сенсор как **CV2003**.
- `addr=0x6a` — это 7-битный I2C-адрес `0x35`; `pid1=2, pid2=3` — ID-регистры
  `0x307a`/`0x3138`, совпадает с прямым чтением chip ID `0x2004` (`0x3003`/`0x3002`).
- `cv2003 20231011 1lane` — сборка драйвера сенсора, MIPI одна линия.
- `set format 0x203` = `FORMAT_1080P25`, то есть вход 1920×1080 — не 5 МП.

Полный лог загрузки (индивидуальные идентификаторы закрашены — серийный номер, MAC,
Tuya device id, UUID, ключи и пароли) приложен: [stock-ipcam-boot.log](stock-ipcam-boot.log).

Задействованные банки регистров: `0x30xx` (тайминги, VTS/HTS, exposure/gain),
`0x31xx`, `0x33xx`, `0x34xx`, `0x35xx`, `0x36xx`, `0x38xx`, `0x39xx` (MIPI).
Зеркало/переворот — reg `0x3028` (бит 1 — flip, бит 0 — mirror; в аргументе стокового `set_flipmirror` наоборот).
Вместе с ним меняется байеровский шаблон ISP: 0 без отражений, 2 при обоих.

### Прочие узлы, которые открывает `ipcam`

`/dev/fh_sadc` (АЦП), `/dev/fh_tsensor` (датчик температуры кристалла), `/dev/crypto`,
`/dev/spi1`, `/dev/atbm_ioctl` (Wi-Fi ATBM603x), `/dev/watchdog`, `/dev/mem`.

## Параметры железа из стокового `config`

Раздел `config` (JFFS2) хранит настройки вендора в текстовом виде — это готовые числа по
железу, снимать их с платы не нужно. Файлы — `hw.conf`, `ipcam.conf`, `ptz.conf`.

### PTZ — `hw.conf`, `ptz.conf`

| Ключ | `st426` | `st515` | Что это |
|---|---|---|---|
| `max_ptz_horizontal_step` | **8000** | **2770** | полный ход pan в шагах (замер `st426`: ~8200 от упора до упора) |
| `max_ptz_vertical_step` | 1200 | 1200 | ход tilt; на деле упор на ~1115, поэтому в проекте предел 1100 |
| `ptz_horizontal_speed` / `ptz_vertical_speed` | 9 / 6 | 9 / 6 | скорости вендора |
| `ptz_home_pos` | 4849,1003 | 1144,815 | стоковое исходное положение (pan, tilt) |
| `ptz_horizontal_convert` / `ptz_vertical_convert` | 0 / 0 | 0 / **1** | инверсия направлений |
| `hardware_change_lamp_mode` | 0 | **1** | режим ламп; что меняет, не разобрано |
| `ptz_support` | 1 | 1 | платформа есть |

**Ход pan у камер разный, а концевиков нет:** с чужим значением мотор бьёт в упор. При запуске
`start.local.sh` читает `hw.conf` своей камеры и дописывает `ptz_pan_steps` и `ptz_tilt_steps` в `vrec.conf`,
если их там ещё нет. Поэтому `vrec.conf` с одной камеры на другую переносить нельзя.

Пресетов в `ptz.conf` 256 слотов, все пустые; есть патрулирование по расписанию (не наша задача).

### Видео — `ipcam.conf`

У обеих камер одинаково.

| Ключ | Значение |
|---|---|
| `venc_width0` × `venc_height0` | **2560 × 1440** (4 МП), `venc_bitrate0=512` |
| `venc_width1` × `venc_height1` | 640 × 480, `venc_bitrate1=256` |
| `img_mirror`, `img_flip` | **1, 1** — картинка перевёрнута по обеим осям |
| `img_rotate` | 0 |

Сенсор cv2003 даёт только **1080p**, а 1440p в стоке — апскейл (вход ISP 1920×1080, подтверждено
и по спектру кадра). Поэтому своё приложение пишет 1080p.

### Звук и подсветка

Железо есть, и сток им пользуется (значения `st426`; ключи ламп, IR-cut и фоторезистора у `st515` те же):

```
audio_enable=1   aenc_type=4   aenc_samplerate=8000   ai_volume=80   ao_volume=100
lamp_type=2      infraredlamp_level=1   whitelamp_level=1   ircut_convert=0
photoresistor_type=1   photoresistor_level=0          ← датчик освещённости есть
led_brightness=40      max_led_brightness=85
img_day_night_lux=3    img_ircut_delay=5   img_day_night_mode=0
```

Микрофон, динамик, ИК, белый свет и фоторезистор сток считает установленными. Выводы света сняты
из `ipcam`: IR-cut — GPIO 4/40, ИК — PWM0, белый — PWM1, фоторезистор — SADC, канал 1. Подробно —
[stock-architecture.md](../custom/app/doc/stock-architecture.ru.md), раздел 3.7.

### Как `ipcam` работает с GPIO

Через `sysfs`, а не через `/dev/mem`: в бинарнике есть `/sys/class/gpio/export`,
`/sys/class/gpio/GPIO%d/value`, `/sys/class/gpio/GPIO%d/direction` (имя каталога —
`GPIO<N>`, не `gpio<N>`). Моторы — исключение: их выводы держит `motor.ko`.

## Чего нет в стоковом busybox

Важно для точки входа и `local_early`: они работают
**до** того, как `start.sh` поставит свой busybox, то есть только этими утилитами.

| Нет | Есть |
|---|---|
| `cut`, `tr`, `head`, `readlink`, `iwconfig`, `fuser`, `id`, `base64`, `uudecode`, `md5sum`, `cksum`, `od`, `uname`, `uptime` | `awk`, `sed`, `grep`, `df`, `free`, `lsmod`, `dmesg`, `ifconfig`, `route`, `netstat`, `ps`, `date`, `insmod`, `mount`, `kill`, `killall`, `dd`, `printf`, `tftp`, `ftpget`, `udhcpc` |

Отсюда правила для кода, который выполняется до своего busybox:

- первое слово из `/proc/uptime` — builtin `read`, а не `cut`;
- имя процесса — `cat /proc/N/comm` (обрезано до 15 символов), а не `readlink /proc/N/exe`;
- `ls -l /proc/N/exe` ссылку показывает, но `readlink` её прочитать нечем.

Заодно: залить бинарник на камеру по telnet нечем (`base64`/`uudecode` нет), а `tftp` с камеры
упирается в NAT, если хост не в её подсети. Рабочий путь — вынуть карту и `deploy.sh --local`.

## Тулчейны и ABI

- **Тулчейн.** Приложение и утилиты собираются одним, вендорский нужен только для модулей ядра:

  | Задача | Чем собирать |
  |---|---|
  | Приложение (видеотракт, SDK Fullhan) | `arm-openipc-linux-musleabi-` **soft-float**, gcc 13.3.0 + musl — [готовый тулчейн OpenIPC](https://github.com/openipc/firmware/releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz), 97 МБ |
  | Свои утилиты (busybox, dropbear, jsonfilter) | тот же, статически |
  | Модули ядра (если понадобятся) | только вендорский `arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0` — vermagic должен совпадать |

  Стоковое окружение: rootfs на **uClibc 0.9.33.2** (классический, не uClibc-ng)
  (`/lib/libuClibc-0.9.33.2.so`, `ld-uClibc.so.0`), `libstdc++.so.6.0.22` (gcc 6.x),
  `libgcc_s`, `libatomic`; ABI — **ARMv7-A, hard-float (EABI5, VFPv4 + NEON)**, как у `ipcam`.
  Ядро собрано `gcc 6.5.0 (arm_multilib_uclibc_20200924)`.

  **Но линковаться со стоком не нужно и нельзя.** `readelf` по файлам:

  ```
  ipcam (из bin/ipcam.lzma):  hard-float ABI, VFPv4, NEONv1, Tag_ABI_VFP_args: VFP registers
                              NEEDED: libpthread libm libdl librt libstdc++ libresolv libgcc_s libc.so.0
                              ← ни одной библиотеки MPP: SDK влинкован статически
  19 библиотек OpenIPC:       soft-float ABI, Tag_CPU_name: "ARM v4T"
  ```

  Смешать не выйдет: линкер отвечает `uses VFP register arguments, <obj> does not`, а multilib
  в тулчейне нет (`-print-multi-lib` → `.;`). Поэтому приложение собирается **soft-float
  целиком**, с musl из тулчейна OpenIPC, и от стокового rootfs не зависит.
  Тулчейн OpenIPC требует GLIBC 2.38 — запускать в контейнере `ipcam-build:24.04`
  (на хосте 2.31, напрямую падает: `GLIBC_2.34 not found`).

  Скачивание и сборка — [BUILD.md](../BUILD.ru.md).

  **Линковка с библиотеками SDK проверена:** пробный `FH_SYS_Init` + `libdsp.so` + `libvmm.so`
  дают рабочий ARM-бинарник (soft-float, `ld-musl-arm.so.1`), ошибки `uses VFP register
  arguments` нет. Что выяснилось попутно:

  - символы разложены не по смыслу имён: `FH_SYS_Init` — в `libdsp.so`, `libvmm.so` даёт
    только `FH_SYS_Vmm*`/`Mmap`, а `buffer_malloc_withname*` — снова в `libvmm.so`.
    Искать символ по всем `.so` (`readelf --dyn-syms`), порядок `-l` задавать вручную:
    `libdsp.so` своих зависимостей в `NEEDED` не объявляет;
  - библиотеки требуют `libc.so.0` (uClibc), musl ставит `libc.so` — закрывается симлинком
    `libc.so.0 → libc.so`, ровно как OpenIPC делает для Goke;
  - пакет OpenIPC `uclibc-compat` (обёртки ABI поверх musl) для Fullhan **не нужен** — в
    `fh8852v200_lite_defconfig` его нет. Если на живой камере полезут странности со
    `stat`/`mmap` из библиотек — смотреть туда.
- **SDK**: видеотракт — проприетарные модули Fullhan FH8852 (MPP Fullhan, не HiSilicon `ot_*`/`mpp`).
  API берётся из заголовков/библиотек Fullhan либо реверсом стоковых `.so` из `appfs`/initramfs.

## Прежний способ: файл `debug` и хук `config/init`

Первая точка входа проекта. Сейчас не используется, её заменила развилка `bootcmd`: она не оставляет
работать ни `system_wapper`, ни вендорский `telnetd`, и для отката достаточно вынуть карту.

Стоковый `run.sh` перед запуском `ipcam` проверяет файл в разделе config:

```sh
if [ -f ${configdir}/debug ] ; then
	exit
fi
```

Проверка стоит после драйверов, сети, Wi-Fi, `telnetd` и `system_wapper`. С пустым файлом `debug` камера
поднимает всё это и не запускает `ipcam`. Создать его можно из root-shell:

```
mkdir -p /tmp/etc/config
mount -t jffs2 /dev/mtdblock3 /tmp/etc/config
touch /tmp/etc/config/debug
sync; umount /tmp/etc/config
```

В config должен оставаться `.tag`: без него `run.sh` считает раздел испорченным и стирает его. Вернуть
обычный запуск — удалить `debug`.

Для автозапуска своего кода в `run.sh` пересобранного appfs был врезан вызов `config/init`
([config-init.sh](../custom/config-init.sh)):

```sh
if [ -x ${configdir}/init ] ; then
    ${configdir}/init &
fi
```

Appfs пересобирается с теми же параметрами, что у стока: `mksquashfs <дерево> appfs_new.bin -comp xz -b 65536
-noappend -all-root`, размер раздела — 5177344 байта.

Полезное, что выяснилось попутно:

- `loadavg` около 1.0 без нагрузки — это поток ядра `[xbus-rx]` (сопроцессор ARC), так и должно быть;
- стоковый `telnetd` слушает IPv6-сокет и виден только в `/proc/net/tcp6`;
- `wlan0` без `ipcam` остаётся `DOWN`: сеть Wi-Fi поднимает он.
