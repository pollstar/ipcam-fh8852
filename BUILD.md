# Сборка и установка

Как собрать приложение `vrec` и всё его окружение, подготовить карту и обновлять камеру.
Устройство камеры описано в [README.md](README.md), план работ — в [ROADMAP.md](ROADMAP.md).

Команды выполняются из корня репозитория, если не сказано иное.

- [Коротко: правка кода](#коротко-правка-кода)
- [Две камеры: st426 и st515](#две-камеры-st426-и-st515)
- [1. Что нужно на ПК](#1-что-нужно-на-пк)
- [2. Первая сборка](#2-первая-сборка)
- [3. Настройки и доступ](#3-настройки-и-доступ)
- [4. Новая карта](#4-новая-карта)
- [5. Автозагрузка с карты](#5-автозагрузка-с-карты)
- [6. Обновление по SSH](#6-обновление-по-ssh)
- [7. Проверка](#7-проверка)
- [8. Откат](#8-откат)
- [9. Частые ошибки](#9-частые-ошибки)

## Коротко: правка кода

Когда всё уже собрано и камера доступна по SSH:

```sh
custom/tools/build.sh
custom/tools/deploy.sh -r admin@st426 app/vrec    # первая камера
custom/tools/deploy.sh -r admin@st515 app/vrec    # вторая
```

`-r` перезапускает приложение: запись и просмотр прерываются на несколько секунд.

## Две камеры: st426 и st515

Сборка одна на обе: тот же `vrec`, драйверы, `boot.scr` и `uRamdisk_prod`. В командах ниже стоит
`st426`; для второй камеры замените на `st515`. Своё у каждой камеры только на карте:

| Файл в `custom/` на карте | Что своё |
|---|---|
| `etc/net.conf` | `MAC` (заводской, строка `mac=` в `mac.conf`), `HOSTNAME`, Wi-Fi |
| `etc/authorized_keys` | ключ для входа: у камер они разные |
| `app/vrec.conf` | ход моторов (8000 и 2770 шагов), `rotate`, пароль RTSP |

`ptz_pan_steps` и `ptz_tilt_steps` камера сама берёт из заводских настроек, если их нет в `vrec.conf`.
Не копируйте `vrec.conf` с одной камеры на другую: с чужим ходом мотор бьёт в упор.

`deploy.sh` без списка файлов не трогает `etc/net.conf` и `etc/authorized_keys`, если они на камере уже есть.

> **Не указывайте для `st515` эти два файла явно**, и проверьте, что они у неё есть: в `custom/sd/etc/`
> лежат настройки `st426`. С ними `st515` получит чужой MAC, то есть тот же адрес в сети, и перестанет
> пускать по своему ключу. `etc/shadow.add` (пароль) при полной заливке заменяется.

Карту для `st515`, разложенную на ПК (`mksd.sh` или `deploy.sh --local`), перед установкой в камеру
поправьте: впишите в `etc/net.conf` её `MAC` и `HOSTNAME=st515`, в `etc/authorized_keys` — её ключ.

## 1. Что нужно на ПК

Соседние каталоги:

```
<каталог внутри $HOME>/
  openipc_st426_8m/   этот репозиторий
    core/             общий код камер, ipcam-core (submodule)
  openipc_v851se/     тулчейн утилит, архивы исходников, Docker-образ (V851, DL)
```

Всё должно лежать внутри `$HOME`: в контейнер монтируется только он.

Общий код скачивается вместе с репозиторием, его коммит записан здесь же:

```sh
git clone --recurse-submodules git@github.com:pollstar/openipc_st426_8m.git
git submodule update --init core      # если склонировано без submodule и после git pull
```

Проверить правку общего кода до коммита — взять его из рабочей копии:
`CORE=$HOME/ipcam-core custom/tools/build.sh`. Готовую правку сначала отправить в `ipcam-core`,
потом перевести на неё камеру:

```sh
git submodule update --remote core
git add core && git commit
```

Программы:

```sh
sudo apt install git curl squashfs-tools u-boot-tools xz-utils cpio dosfstools fdisk
```

Ещё нужен Docker, доступный без `sudo`. Из `openipc_v851se` берутся:

| Что | Где | Для чего |
|---|---|---|
| Образ `openipc-build:24.04` | собирает `openipc_v851se/firmware/build.sh` | вся сборка: тулчейну нужен более новый glibc, чем на хосте |
| Тулчейн hard-float и исходники busybox, dropbear | `firmware/output/` после сборки OpenIPC | `build_static.sh`, `build_jsonfilter.sh`, `build_mdnsd.sh` |
| Архивы live555, mbedTLS, libsrtp, json-c, jsonpath, libubox | `sdk/dl/` | `build_live555.sh`, `build_webrtc.sh`, `build_jsonfilter.sh` |

Если архива нет, ссылка на загрузку есть в шапке одноимённого скрипта в `core/tools/`.

Нужен и дамп флеша **своей** камеры, `dump/full.bin`: из него берутся модули ядра, модель детекции
и голосовые подсказки. Как снять — README, «Дамп флеша на SD». Распаковать раздел `appfs`:

```sh
dd if=dump/full.bin of=dump/mtd_appfs.bin bs=1K skip=2560 count=5056
unsquashfs -d dump/appfs dump/mtd_appfs.bin
```

## 2. Первая сборка

Всё в этом разделе, кроме `build.sh`, делается один раз.

```sh
# тулчейн и библиотеки Fullhan (скачиваются, суммы сверяются)
custom/tools/get_toolchain.sh
custom/tools/get_sdk_libs.sh

# библиотеки, которые линкуются в vrec
custom/tools/build_live555.sh       # RTSP
custom/tools/build_webrtc.sh        # WebRTC: mbedTLS и libsrtp

# утилиты для карты
custom/tools/build_static.sh        # busybox, dropbear
custom/tools/build_jsonfilter.sh    # без него не работает HTTP API
custom/tools/build_mdnsd.sh         # http://st426.local

# файлы из dump/appfs
custom/tools/get_drivers.sh         # модули ядра, прошивка ARC, Wi-Fi
custom/tools/get_model.sh           # модель детекции людей
custom/tools/get_sensor.sh          # заводские профили картинки сенсора (день и ночь)
custom/tools/get_voices.sh          # голосовые подсказки: en (по умолчанию), zh, tone

# приложение и сторожевой таймер wdog
custom/tools/build.sh
```

Результат лежит в `custom/app/out/sd/custom/`; каталог повторяет `custom/` на карте. В git он не идёт.

Другие цели:

```sh
custom/tools/build.sh core-info     # какие функции включены
custom/tools/build.sh clean         # удалить объектные файлы и vrec
```

`clean` не трогает live555, mbedTLS и утилиты. Функции включаются ключами `FEAT_*` в
[custom/app/board.mk](custom/app/board.mk). Не включайте функцию, пока её `hal_*.c` — заглушка:
приложение соберётся, но не запустится.

Приложение собирается soft-float, утилиты — hard-float. Это намеренно, причина — README,
«Чем работать дальше».

## 3. Настройки и доступ

Сделать до первой раскладки карты. Файлы лежат в `custom/sd/` и попадают на карту в `custom/`.

**Вход по SSH.** Без ключа или пароля на камеру потом не зайти. Пользователь — `admin`
(`etc/passwd.add`), нужен хотя бы один способ:

```sh
# ключ
cp ~/.ssh/<ключ>.pub custom/sd/etc/authorized_keys

# пароль: вписать полученный хеш в shadow.add
cp custom/sd/etc/shadow.add.sample custom/sd/etc/shadow.add
python3 -c "import crypt, getpass; print(crypt.crypt(getpass.getpass(), crypt.mksalt(crypt.METHOD_SHA512)))"
```

Оба файла в `.gitignore`.

**Сеть, время, порты** — `custom/sd/etc/net.conf`. Для другой камеры обязательно замените `MAC`.
Этот файл хранится в git: пароль Wi-Fi вписывайте только в копию на карте.

**Приложение** — `app/vrec.conf` на карте, образец — `custom/sd/app/vrec.conf.sample`. Без строки
`rtsp_auth=имя:ПАРОЛЬ` поток RTSP открыт всем в сети.

Удобный псевдоним в `~/.ssh/config` на ПК:

```
Host st426
    HostName <адрес камеры>
    User admin
    IdentityFile ~/.ssh/<ключ>
    IdentitiesOnly yes

Host st515
    HostName <адрес второй камеры>
    User admin
    IdentityFile ~/.ssh/<ключ второй камеры>
    IdentitiesOnly yes
```

## 4. Новая карта

> **`mksd.sh` стирает карту целиком**, включая записи. Имя устройства проверьте через `lsblk`.

```sh
sudo custom/tools/mksd.sh /dev/sdX
```

Скрипт создаёт два раздела FAT32 (система, 1 ГиБ, и записи), раскладывает `custom/` и просит
подтверждения. Старый системный раздел он сохраняет в `custom/app/out/sd_backup/<дата>/`, но
обратно возвращает только `custom/`, причём файлы из репозитория ложатся поверх. Поэтому после него:

- положите в корень первого раздела `boot.scr` и `uRamdisk_prod` — из бэкапа или из раздела 5;
- верните из бэкапа свои `custom/etc/net.conf` и `custom/etc/authorized_keys`, если они отличались (у `st515` — всегда).

Разложить дерево без разметки, на уже смонтированную карту:

```sh
custom/tools/deploy.sh --local /media/<пользователь>/CAMSYS/custom
```

Эта команда тоже заменит `net.conf` и `authorized_keys` версиями из `custom/sd/etc/`.

## 5. Автозагрузка с карты

Камера с подготовленной картой грузит своё окружение, без карты — сток. Нужны две части: файлы
в корне карты и один раз изменённый `bootcmd` во флеше. Подробности —
[custom/boot/README.md](custom/boot/README.md).

**Файлы на карте.** Нужна корневая ФС, снятая с работающей камеры:

```sh
mkdir rootfs
ssh st426 'cd / && tar cf - bin etc lib root sbin usr' | tar xf - -C rootfs
custom/boot/build.sh rootfs custom/boot/out
cp custom/boot/out/boot.scr custom/boot/out/uRamdisk_prod <корень первого раздела карты>/
```

Если камера уже работает на своём окружении, в `rootfs/etc/` попадут подмонтированные
`passwd` и `shadow` с хешем вашего пароля. Не выкладывайте ни `rootfs/`, ни собранный образ
и не добавляйте их в git.

**`bootcmd` во флеше.** Делается один раз на камеру. На `st426` и `st515` уже сделано (2026-12-26 и 2026-12-28).

> **Опасная операция.** Запись идёт в раздел загрузчика. При сбое камеру оживит только
> программатор, поэтому сначала убедитесь, что полный дамп этой камеры сохранён на ПК.
> `saveenv` из U-Boot не поможет: он молча ничего не пишет.

```sh
# снять раздел и подготовить новый
ssh st426 '/tmp/bin/base64 /dev/mtd0' | base64 -d > mtd0.bin
python3 custom/boot/write_env.py mtd0.bin \
  'fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000; bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000' \
  mtd0_new.bin
stat -c '%s %n' mtd0.bin mtd0_new.bin        # оба ровно 262144 байта, иначе не продолжать

# залить и сверить: суммы должны совпасть
base64 mtd0_new.bin | ssh st426 'base64 -d > /tmp/mtd0_new.bin'
md5sum mtd0_new.bin; ssh st426 'md5sum /tmp/mtd0_new.bin'

# записать; питание не отключать
ssh st426 'flashcp -v /tmp/mtd0_new.bin /dev/mtd0'
```

## 6. Обновление по SSH

```sh
custom/tools/deploy.sh -r admin@st426 app/vrec                 # только приложение
custom/tools/deploy.sh admin@st426 svc/wifi.sh start.local.sh  # отдельные файлы
```

Пути указываются относительно `custom/` на карте. Зависимости (`lib/json.sh`, `bin/jsonfilter`,
`api.d`) скрипт добавляет сам. Изменения в `start.sh`, `start.local.sh`, `wdog` и драйверах
вступают в силу после перезагрузки.

Без списка файлов заливается всё, кроме `etc/net.conf` и `etc/authorized_keys`, уже имеющихся на камере:
скрипт напишет «оставлен как был». Чтобы заменить их, укажите файл явно, но сначала сохраните прежний:
`ssh st426 'cat /mnt/sdcard/custom/etc/net.conf' > net.conf.camera`

`scp` с этой камерой не работает. Один файл передаётся так: `ssh st426 'cat > /путь' < файл`.

## 7. Проверка

```sh
md5sum custom/app/out/sd/custom/app/vrec
ssh st426 'md5sum /mnt/sdcard/custom/app/vrec; tail -20 /tmp/app.log; cat /tmp/vrec.json'
```

Суммы должны совпасть, в `vrec.json` должно быть `"state":"running"` и `fps` около 25.

- страница: `http://st426.local/` (у второй камеры — `http://<HOSTNAME из net.conf>.local/`)
- RTSP: `rtsp://имя:пароль@<адрес камеры>/stream`

Остановить и запустить приложение (остановка занимает около 6 с):

```sh
ssh st426 'sh /mnt/sdcard/custom/app/run.sh stop'
ssh st426 '. ~/.profile; sh /mnt/sdcard/custom/app/run.sh restart'
```

Не снимайте `vrec` и `wdog` через `kill -9`: без `wdog` камера перезагрузится примерно через 35 с.

## 8. Откат

| Что случилось | Что делать |
|---|---|
| Новая сборка `vrec` не работает | вернуться на прежний коммит, выполнить `git submodule update --init core` (вернёт и общий код), собрать, залить `app/vrec` |
| Не стартует своё окружение | создать на карте файл `custom/disable`: `start.sh` не запустится. Сети и SSH тогда тоже нет, доступ только через UART; чтобы вернуть, удалить файл на ПК |
| Нужен сток | выключить камеру и вынуть карту. В стоке открыт вендорский доступ (`system_wapper`, `telnetd:2360`), поэтому не оставляйте её так в общей сети |
| Вернуть стоковый `bootcmd` | записать `dump/mtd_uboot.bin` через `flashcp`, как в разделе 5 (для `st515` подходит тот же файл, `dump/unit191/mtd0.bin` ему идентичен) |
| Камера не грузится совсем | программатор и полный дамп **этой** камеры: `dump/full.bin` у `st426`, `dump/unit191/full191.bin` у `st515` |

## 9. Частые ошибки

| Сообщение или признак | Причина |
|---|---|
| `GLIBC_2.34 not found` | компилятор запущен на хосте; собирать через `custom/tools/build.sh` |
| `нет образа openipc-build:24.04` | собрать его: `openipc_v851se/firmware/build.sh` |
| `не найден ipcam-core` | `git submodule update --init core` или задать `CORE=<путь>` |
| `нет live555 в …`, `нет mbedTLS и libsrtp в …` | не выполнены `build_live555.sh`, `build_webrtc.sh` |
| `uses VFP register arguments` | в `vrec` попала библиотека hard-float |
| `нет bin/jsonfilter в источниках` | не выполнен `build_jsonfilter.sh` |
| После загрузки с новой карты SSH молчит около 2 минут | нормально только в первый раз: ядро набирает энтропию |
