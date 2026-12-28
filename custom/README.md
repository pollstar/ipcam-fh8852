# custom/ — свои исходники для закрепления в прошивке

## Что где лежит

```
custom/
  config-init.sh        точка входа → config/init во флеше (раздел config, jffs2)
  sd/                   то, что лежит на карте и правится без перепрошивки
    start.local.sh        платформенные шаги для ipcam-core/runtime/start.sh
    etc/net.conf          сеть, время, порты
    etc/passwd.add        свои пользователи (дописываются к стоковому /etc/passwd)
    etc/shadow.add.sample образец: хеш пароля; свой shadow.add в git не идёт
    app/app.conf          что запускает ipcam-core/runtime/app/run.sh
  app/                  своё приложение (видеотракт), см. app/board.mk
  tools/                сборка и заливка
    get_toolchain.sh      тулчейн приложения (soft-float musl, FH8852)
    build.sh              сборка приложения в контейнере
    build_live555.sh      live555 для RTSP: один раз, до build.sh
    build_webrtc.sh       mbedTLS и libsrtp для WebRTC: один раз, до build.sh
    build_aacenc.sh       vo-aacenc, кодер AAC для микрофона: один раз, до build.sh
    build_static.sh       статические busybox и dropbear (hard-float musl, V851SE)
    build_jsonfilter.sh   jsonfilter (нужен HTTP API)
    get_drivers.sh        стоковые .ko и прошивка ARC из dump/appfs → на карту, в driver/
    deploy.sh             заливка на карту: по SSH или --local на вынутую карту
  sensor/               регистры сенсора cv2003
```

Общая часть (порядок запуска, надзиратель приложения, страница и HTTP API, заливка) —
в `core/` (submodule `ipcam-core`); граница и очередь выноса — `core/doc/runtime.md`.

## Механизм автозапуска (хук в appfs)

Штатные `rcS` (initramfs) и `run.sh` (squashfs appfs) — read-only между
перезагрузками; записываемый только раздел **config** (jffs2, `mtdblock3`).
Поэтому точку автозапуска врезаем **один раз** в `run.sh` пересобранного
squashfs, а сам запускаемый код держим в config и правим без перепрошивки.

Врезка в `run.sh` (перед `if [ -f ${configdir}/debug ]`):

```sh
if [ -x ${configdir}/init ] ; then
    ${configdir}/init &
fi
```

То есть при каждой штатной загрузке `run.sh` выполняет `/tmp/etc/config/init`,
если он есть и исполняемый. Дальше свой код меняется правкой этого файла по
telnet — пересобирать appfs не нужно.

Полная цепочка загрузки:

```
Питание → U-Boot → ядро (initramfs) → rcS → mount appfs (mtdblock2)
  → run.sh → telnetd:2360 → [ХУК] config/init → debug → exit (ipcam не стартует)
```

## config-init.sh → /tmp/etc/config/init

Задача точки входа ровно одна: **смонтировать карту и запустить с неё
`ipcam-core/runtime/start.sh` в фоне.** Логика запуска в неё не переезжает — этот файл
живёт во флеше и правится тяжелее всего.

Карту монтирует она сама (`/dev/mmcblk0p1` → `/mnt/sdcard`): стоковый `run.sh` карту
не монтирует вообще, у вендора это делал `ipcam` через `system_wapper`, а `ipcam` мы
не запускаем. Узел появляется не сразу, поэтому есть ожидание до 10 с.

Чего она больше **не** делает (было раньше, убрано на этапе 3.2):

- не подменяет хеш root в `/etc/shadow` — свои пользователи заводятся через
  `sd/etc/passwd.add` + `shadow.add`, доступ — dropbear:22 (`start.sh`);
- не убивает `system_wapper` и вендорский `telnetd` — это платформенные шаги,
  они переехали в `sd/start.local.sh` (`local_early`). Обе меры временные, до этапа 4.4.

### Путь отката без паяльника

Хук врезан в appfs и выполняется всегда, поэтому отката «вынуть карту» в том смысле,
как у V851SE, здесь нет. Отказов предусмотрено три, от мягкого к жёсткому:

1. файл-флаг `<карта>/custom/disable` — карта на месте, своё окружение не стартует;
2. нет карты / не монтируется / нет `start.sh` — выходим молча;
3. убрать `config/init` или снять с него `+x` — хук не вызывается совсем.

Во всех трёх случаях скрипт завершается кодом 0, стоковый `run.sh` идёт дальше до
`debug`-exit, а с ним до сети и telnet — то есть камера остаётся доступной.

## Доступ на камеру

Пока на карте нет своих учётных данных, единственный вход — вендорский `telnetd -p 2360`
под стоковым root. Поэтому `local_early` гасит его **только тогда, когда есть чем зайти
взамен**: есть `sd/etc/passwd.add` вместе с `shadow.add` или `authorized_keys` (и собранный
`bin/dropbear`), либо файл-флаг `sd/etc/telnet`. Иначе он остаётся жить, и в лог идёт
предупреждение — иначе первая же заливка отрезала бы доступ до перепрошивки appfs.

**Пароли и заводской MAC в git не хранятся.** В `sd/etc/net.conf` MAC — плейсхолдер
(настоящий в `dump/config/mac.conf`, а `dump/` в `.gitignore`); `shadow.add` и
`authorized_keys` тоже в `.gitignore`, в репозитории только `shadow.add.sample`.
Сгенерировать хеш (`$6$` понимают и стоковая uClibc, и musl нашего dropbear):

```sh
python3 -c "import crypt; print(crypt.crypt('ВАШ_ПАРОЛЬ', crypt.mksalt(crypt.METHOD_SHA512)))"
```

### Вход по ключу и по паролю

Работают оба способа — проверено на живой камере после полной перезагрузки.
Ключ кладётся в `sd/etc/authorized_keys` (один или несколько, по строке на ключ):

```sh
ssh-keygen -t ed25519 -f ~/.ssh/ipcam -N "" -C "ipcam-st426"
cp ~/.ssh/ipcam.pub custom/sd/etc/authorized_keys
```

Дальше `start.sh` на каждой загрузке копирует файл в домашний каталог из
`passwd.add` (`/tmp/home/admin/.ssh/`) и ставит 700/600 — без этих прав dropbear
ключ игнорирует. Каталог обязан быть в `/tmp`: на FAT прав и владельца нет,
а `/tmp` — tmpfs, поэтому раскладка проверяется только перезагрузкой.

Парольный вход остаётся рабочим (`DROPBEAR_SVR_PASSWORD_AUTH 1`) — ключ его не
отменяет. Это намеренно: пароль нужен, когда на свежей карте ключа ещё нет.
Чтобы оставить только ключ, достаточно убрать `shadow.add` с карты.

Две грабли при заходе с хоста:

- `sshpass` без `-o PreferredAuthentications=password` получает
  `Permission denied` — клиент успевает исчерпать попытки на ключах;
- `scp` на эту камеру не работает: dropbear собран без серверной части.
  Мелкие файлы — `ssh st426 'cat > файл'`, крупные — прямо на карту.

SSH отвечает сразу после загрузки благодаря seed генератора случайных чисел на карте
(`etc/seedrng/seed.credit`, функция `seed_random` в `sd/start.local.sh`). На новой карте seed
ещё нет: первая загрузка молчит ~2 минуты при открытом порте 22 — это не зависание, ядро
набирает энтропию. Файл секретный, на другую камеру его не копировать.

Удобно прописать алиас в `~/.ssh/config`:

```
Host st426
    HostName 192.168.0.195
    User admin
    IdentityFile ~/.ssh/ipcam
    IdentitiesOnly yes
```

## Пересборка appfs (squashfs)

Параметры совпадают со стоком: `-comp xz -b 65536`. Образ влезает в раздел
appfs (0x4f0000 = 5177344 б):

```sh
mksquashfs <дерево-appfs> appfs_new.bin -comp xz -b 65536 -noappend -all-root
```

Запись из U-Boot (appfs @ 0x280000 во флеше):

```
tftp 0xa1000000 appfs_new.bin
crc32 0xa1000000 $filesize        # сверить с хостовым zlib.crc32
sf probe 0
sf erase  0x280000 0x4a0000       # размер округлён вверх до eraseblock 64K
sf write  0xa1000000 0x280000 $filesize
sf read   0xa2000000 0x280000 $filesize   # обратная проверка
crc32 0xa2000000 $filesize
```

Откат — полный дамп `dump/full.bin` (в git не идёт, `dump/` в `.gitignore`).
