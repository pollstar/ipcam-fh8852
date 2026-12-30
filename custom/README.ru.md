[English](README.md) | **Русский**

# custom/ — своё окружение и приложение камеры

Как собрать и установить — [BUILD.md](../BUILD.ru.md). Как устроено — [own-architecture.md](app/doc/own-architecture.ru.md).

## Что где лежит

```
custom/
  boot/                 загрузка с карты: boot.scr, корневая ФС, правка bootcmd
  config-init.sh        прежняя точка входа (хук config/init), не используется
  sd/                   то, что лежит на карте и правится на ПК или по SSH
    start.local.sh        платформенные шаги для ipcam-core/runtime/start.sh
    etc/net.conf          сеть, время, порты
    etc/passwd.add        свои пользователи (дописываются к стоковому /etc/passwd)
    etc/shadow.add.sample образец: хеш пароля; свой shadow.add в git не идёт
    app/app.conf          что запускает ipcam-core/runtime/app/run.sh
  app/                  своё приложение (видеотракт), см. app/board.mk
  tools/                сборка и заливка
    get_toolchain.sh      тулчейн (soft-float musl, FH8852)
    get_sources.sh        архивы исходников для build_*.sh
    docker_image.sh       Docker-образ для сборок (docker/Dockerfile), вызывается сам
    build.sh              сборка приложения в контейнере
    build_live555.sh      live555 для RTSP: один раз, до build.sh
    build_webrtc.sh       mbedTLS и libsrtp для WebRTC: один раз, до build.sh
    build_aacenc.sh       vo-aacenc, кодер AAC для микрофона: один раз, до build.sh
    build_static.sh       статические busybox и dropbear
    build_jsonfilter.sh   jsonfilter (нужен HTTP API)
    build_https.sh        lighttpd для svc/https.sh
    build_onvif.sh        сервер ONVIF для svc/onvif.sh
    build_mqtt.sh         mosquitto_pub и mosquitto_sub для svc/mqtt.sh
    get_drivers.sh        стоковые .ko и прошивка ARC из dump/appfs → на карту, в driver/
    deploy.sh             заливка на карту: по SSH или --local на вынутую карту
  sensor/               регистры сенсора cv2003
```

Общая часть (порядок запуска, надзиратель приложения, страница и HTTP API, заливка) —
в `core/` (submodule `ipcam-core`); граница и очередь выноса — `core/doc/runtime.md`.

## Как это запускается

```
U-Boot (bootcmd) → boot.scr с карты → заводское ядро + uRamdisk_prod
  → rcS (custom/boot/rcS) монтирует карту в /mnt/sdcard → custom/start.sh
  → start.local.sh: модули ядра, моторы → службы svc/ → приложение vrec
```

Файл `custom/disable` на карте отключает всё своё: `start.sh` не запускается.

Раньше точкой входа был хук в пересобранном appfs. Он описан в
[doc/stock-firmware.md](../doc/stock-firmware.ru.md#прежний-способ-файл-debug-и-хук-configinit).

## Пароли и MAC

В git не хранятся. `shadow.add` и `authorized_keys` в `.gitignore`, в репозитории только `shadow.add.sample`; `MAC` в
`sd/etc/net.conf` пустой, свой вписывается на карте.

## Вход по ключу и по паролю

Работают оба способа.
Ключ кладётся в `sd/etc/authorized_keys` (один или несколько, по строке на ключ):

```sh
ssh-keygen -t ed25519 -f ~/.ssh/ipcam -N ""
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
