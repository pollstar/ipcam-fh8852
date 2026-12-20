# ROADMAP — ST426-8M (Fullhan FH8852V201)

Рабочий план и отметки о выполнении. Факты по железу, разметке флеша и способам доступа —
в [README.md](README.md); сюда дублировать не нужно, только ссылаться.

Легенда: ☐ не начато · ◑ в работе · ✅ сделано.

---

## Этап 0 — Дамп флеша ✅

- [x] Поймать U-Boot по UART, прервать autoboot (пробел/Ctrl+C, `bootdelay=1`).
- [x] Определить SoC (`chipinfo` → **Fullhan FH8852V201**, не cv610), флеш (`sf probe` → NOR 8 МБ), RAM, разметку (`printenv`).
- [x] Подготовить SD (MBR + FAT32; exFAT U-Boot не читает).
- [x] Снять полный дамп: `sf read 0xa1000000 0 0x800000` → `fatwrite mmc 0:1 ... full.bin 0x800000`.
- [x] Проверить целостность: `crc32` до записи и после `fatload` совпали (`afa92601`).
- [x] Скопировать на ПК → `dump/full.bin` (+ `SHA256SUMS`).

Результат: см. README → «Разметка флеша», «Дамп флеша на SD».

## Этап 1 — Разбор стока ◑

- [x] Разрезать дамп по `mtdparts` → `dump/mtd_*.bin`.
- [x] Распаковать `appfs` (SquashFS/xz) → `dump/appfs/`, `config` (JFFS2) → `dump/config/`.
- [x] Найти точку запуска приложения: `appfs/run.sh` (разобран в README → «Запуск приложения»).
- [x] Получить root-доступ: `rdinit=/bin/sh` в bootargs (README → «Доступ root»).
- [x] Достать `/etc/passwd` и хеш root (`dump/shadow_root.txt`).
- [x] Определить libc rootfs: **uClibc 0.9.33.2**, armhf (VFPv4/NEON), libstdc++ gcc 6.x (README → «Чем работать дальше»).
- [x] Осмотреть `/etc/init.d/rcS`, `/init`, `/nfsroot`: полная цепочка старта до `run.sh` (README → «Цепочка старта»).
- [x] Понять, как монтируется `appfs`: `mount -t squashfs /dev/mtdblock2 /usr/app` в rcS. В live-shell без `mtdparts=` разметка другая — mtdblock2 ≠ appfs!
- [x] Выяснить, кто держит watchdog: `fh_wdt` встроен, взводит и кормит его только `ipcam` (README → «Watchdog»).
- [x] Загрузиться в rdinit-shell с `mtdparts=` и проверить `/proc/mtd`: штатные 5 разделов, appfs (squashfs) и config (jffs2) монтируются; узлы `/dev/mtd*` — через `mknod` (README → «Доступ root»).
- [x] Список и назначение стоковых `.ko` (vmm/xbus_rpc/media_process/isp/enc/jpeg/nna/motor) и их параметры
      загрузки: разобраны `.modinfo` (vermagic 4.9.129, зависимости, parm), dev/proc-узлы, карта памяти
      `mmz` (README → «Стоковые модули ядра»). Найден незагружаемый стоком `bgm.ko` (детекция движения).
- [x] Сенсор: cv2003 подтверждён (`cv2003 20231011 1lane`), IQ — `sensor/cv2003_mipi*_attr.hex`,
      отдельного `libsns` нет (влинкован в `ipcam`), шина `/dev/i2c-0`, reset-GPIO 13.
- [x] Сенсор: I2C-адрес и регистровая последовательность инициализации сняты из `ipcam`:
      `/dev/i2c-0`, slave 0x35 (запасной 0x36), reg 16 бит / data 8 бит, ID-регистры
      0x307a (0x02/0x20) и 0x3138 (0x03); четыре таблицы по 52 пары для 1080P15/20/25/30
      выгружены в `custom/sensor/cv2003_regs.txt` (README → «Сенсор»).
- [ ] (Опц.) Подобрать пароль root по хешу — нужен `john`/`hashcat` (не установлены; дать команду установки).

## Этап 2 — Точка входа без пересборки прошивки ◑

- [x] Проверить гипотезу: файл `debug` в разделе config (`/tmp/etc/config/debug`) останавливает `run.sh` до `ipcam`.
  Подтверждено статически на **стоковом** `run.sh` (взят из среза `appfs` в `full.bin`, SHA-256 сходится
  с `mtd_appfs.bin`): блок `if [ -f ${configdir}/debug ] ; then exit; fi` — вендорский, стоит после
  драйверов/сети/Wi-Fi и до `ipcam`. Файл только читается (`access()` в NVR-дискавери `ipcam`),
  нигде не создаётся и не удаляется; в стоковом config его не было (README → «Файл `debug`»).
- [x] Записать `debug` в JFFS2-раздел config, не трогая остальное: из rdinit-shell (`mount` mtdblock3 → `touch debug` → `sync` → `umount`); после перемонтирования файл на месте, `.tag` цел, занято 268K из 512K (README → «Файл debug»).
- [ ] Убедиться, что после этого драйверы, сеть и Wi-Fi подняты, а приложение Tuya не стартует.
  Проверять загрузкой «rdinit-shell → правка inittab в RAM → `exec /sbin/init`» (README → «Штатная
  загрузка с shell»): при обычной загрузке на UART только `login`. Смотреть `ps`, `lsmod`, `ifconfig -a`,
  fd на `/dev/watchdog`, `uptime` через 10+ минут.
- [x] Разобрать, что стартует до проверки `debug`: `import_custom` только копирует конфиги (не хук),
  `system_wapper` — сетевой помощник вендора, выполняет команды; `reboot`/watchdog не трогает.
- [ ] Повесить туда автозапуск своего скрипта (из config или с SD).
- [ ] (Опц.) Изучить заводской путь обновления с SD: `recovery.ini` / `WS03T.recovery` (`bootupdate 3`).
- [ ] Решить способ персистентности: раздел config vs SD vs свой раздел — с оглядкой на место (config всего 512K).

## Этап 3 — Свой runtime (доступ, сеть) ☐

- [ ] Собрать статический busybox и dropbear/telnetd под ARMv7+uclibc (тулчейн из этапа 1).
- [x] Автозапуск: хук `config/init` в пересобранном appfs; telnet 2360 с известным паролем.
- [x] Свой root-пароль: хук подменяет хеш root в `/etc/shadow` (RAM) и перезапускает telnetd.
- [x] Проверить стабильность: watchdog не перезагружает, приложение Tuya не запускается.

## Этап 4 — Своё приложение (видео) ☐

> ⚠️ **Безопасность — обязательно к этапу 4.** Пока работает стоковый `run.sh` (мы лишь
> останавливаемся на `debug`-exit), вендорский `system_wapper` **запускается** и держит
> **бэкдор UDP 6789 на 0.0.0.0** — удалённое выполнение команд от root без аутентификации
> с любого узла сети (разбор — в README, раздел «`system_wapper`»). При переходе на своё
> приложение бэкдор **должен быть отключён**: в своей точке входа (взамен стокового `run.sh`)
> не копировать и не запускать `system_wapper`, а `telnetd -p 2360` заменить на доступ с
> нормальной аутентификацией (свой dropbear/telnet). Без ipcam у `system_wapper` не остаётся
> клиентов — выкидывается целиком.

- [ ] **Отключить бэкдор `system_wapper` (UDP 6789) и небезопасный `telnetd:2360`** —
      перейти со стокового `run.sh` на свой, где они не поднимаются.
- [ ] Найти/собрать SDK Fullhan FH8852 (MPP Fullhan, не HiSilicon): заголовки и библиотеки.
- [ ] Поднять тракт на стоковых `.ko`: VI (сенсор cv2003 через ISP) → VENC (H.264).
- [ ] Писать поток в файлы на SD; затем RTSP.
- [ ] Страница управления / простой веб-интерфейс (в стоке есть `thttpd`).
- [ ] Звук/PTZ/ИК-подсветка/NPU — по необходимости (модули `motor`, `nna`, GPIO подсветки).

---

## Журнал

- **2026-12-20** — Этап 0 завершён; этап 1 начат. Выяснено, что SoC — Fullhan FH8852V201
  (а не Hi3516CV610), получен root через `rdinit=/bin/sh`, разобраны appfs/config/run.sh.
  README переписан под Fullhan (коммит `ac23bab`).
- **2026-12-20** — В live-shell: libc uClibc 0.9.33.2 (armhf), цепочка init → rcS → run.sh,
  appfs монтируется с `mtdblock2` напрямую, watchdog взводит только `ipcam`. Найдено: без
  `mtdparts=` в bootargs ядро использует свою разметку — для работы с разделами её передавать.
- **2026-12-20** — Проверена загрузка rdinit-shell с `mtdparts=`: `/proc/mtd` показывает
  uboot/kernel/appfs/config/data, `mtdblock2` = appfs (squashfs), `mtdblock3` = config (jffs2).
  devtmpfs в ядре нет — узлы `/dev/mtd*` создаются `mknod`. Autoboot прерывается только
  Ctrl+C/пробелом после строки `Hit any key` (раньше FIFO, видимо, очищается).
- **2026-12-20** — Этап 2: записан `debug` в config. Распакован initramfs из Image (XZ-поток
  со смещения 4385200): на консоли `ttyS0::respawn:/bin/login`, askfirst-shell закомментирован —
  при штатной загрузке без пароля не войти. Обход: из rdinit-shell поправить inittab в RAM и
  `exec /sbin/init`. `import_custom` хуком не является, `system_wapper` reboot/watchdog не трогает.
- **2026-12-20** — Этап 1: разобраны стоковые модули. vermagic у всех — `4.9.129 preempt
  mod_unload ARMv7 p2v8`; `media_process` — корень зависимостей (от него isp/enc/jpeg/nna/bgm),
  `xbus_rpc` поднимает второе ядро ARC с RT-Thread (`rtthread_arc.bin`, `fa=0xbff80000`).
  Адрес `mmz=0xA2580000` оказался ровно границей `mem=38400K` — при смене `mem=` пересчитывать.
  Обнаружен `bgm.ko` (аппаратная детекция движения): лежит в appfs, но `load_driver.sh` его не
  грузит, хотя `ipcam` его ищет. Сенсор cv2003 статически влинкован в `ipcam`, MIPI 1 lane.
- **2026-12-20** — Этап 3 завершён: пересобран appfs (squashfs xz/64K) с хуком в `run.sh`
  (`[ -x config/init ] && config/init &` перед `debug`-exit), записан в раздел appfs @ 0x280000
  из U-Boot (`sf erase/write`, CRC32 сверен). Закрепляемый `config/init` подменяет хеш root в
  `/etc/shadow` на свой `$6$` и перезапускает telnetd. Проверено на штатной загрузке (передёрнуто
  питание): вход `telnet 192.168.0.195 2360` под `root` с заданным паролем работает, ipcam не
  стартует, система стабильна. Исходники — `custom/` (пароль в git не хранится).
- **2026-12-20** — Этап 1: распакован `ipcam.lzma` (5.9 МБ ARM ELF, символы не вырезаны) и
  разобран тракт сенсора. Подтверждено: обычный `i2c-dev` (`I2C_SLAVE`/`I2C_RDWR`), cv2003 на
  7-битном адресе 0x35 (альтернатива 0x36 — в прошивке 8-битные 0x6a/0x6c), 16-битный регистр
  и 8-битные данные (`mode=2` в `SensorDevice_Init`). Детекция `FHAdv_MS_sensor_ProbeAndCreate`
  перебирает CV2003→GC2083→GC2063→GC2053 и сверяет 0x307a/0x3138. Извлечены все четыре
  таблицы инициализации (`Sensor_Cfg_CV2003_MIPI_*`, по 52 пары reg/val) и таблица режимов
  `@0x5b8fb0`; VTS в регистрах вдвое больше поля геометрии (полустроки) — сходится.
