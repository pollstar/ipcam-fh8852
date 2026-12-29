[English](BUILD.md) | **Русский**

# Как повторить: сборка и установка

Путь от заводской камеры до своего приложения. Выполняйте разделы по порядку: до раздела 9 во флеш камеры
ничего не пишется. Что это за проект — в [README.md](README.ru.md), как устроена заводская прошивка — в
[doc/stock-firmware.md](doc/stock-firmware.ru.md).

- [1. Та ли это камера](#1-та-ли-это-камера)
- [2. Что понадобится](#2-что-понадобится)
- [3. Дамп флеша](#3-дамп-флеша)
- [4. Исходники и инструменты](#4-исходники-и-инструменты)
- [5. Сборка](#5-сборка)
- [6. Доступ](#6-доступ)
- [7. Карта](#7-карта)
- [8. Первый запуск, без записи во флеш](#8-первый-запуск-без-записи-во-флеш)
- [9. Автозагрузка](#9-автозагрузка)
- [10. Проверка](#10-проверка)
- [11. Обновление по SSH](#11-обновление-по-ssh)
- [12. Несколько камер](#12-несколько-камер)
- [13. Откат](#13-откат)
- [14. Частые ошибки](#14-частые-ошибки)

Команды на ПК выполняются из корня репозитория, если не сказано иное.

## 1. Та ли это камера

Под одним названием в магазинах продают разную начинку, поэтому проверяйте чип, а не наклейку. Подключитесь к
UART (раздел 2), включите камеру и сразу нажимайте пробел: на прерывание загрузки есть около секунды. В
приглашении `U-Boot>` выполните:

```
chipinfo
printenv
```

| Что | Должно быть |
|---|---|
| `chipinfo` | `plat_id 0x20102801`, `chip_id 0x8852a201` |
| `product` в `printenv` | `WS03T` |
| `mtdparts` в `bootargs` | `256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)` |

Если чип или разметка другие, дальше не идите: адреса и модули ядра не подойдут.

## 2. Что понадобится

- **Адаптер USB-UART** с уровнями, подходящими плате (измерьте, прежде чем подключать). Скорость 115200, 8N1.
  Нужны все три линии: GND, RX и TX, без TX загрузку не прервать.
- **Карта microSD.** Проект проверен на 128 ГБ. Содержимое будет стёрто.
- **ПК с Linux и Docker**, доступным без `sudo`. Каталог проекта должен лежать внутри `$HOME`: в контейнер
  монтируется только он.
- **Желательно программатор SPI** (например, CH341A): единственный способ оживить камеру, если испорчен
  загрузчик.

```sh
sudo apt install git curl squashfs-tools u-boot-tools xz-utils cpio dosfstools fdisk parted python3
```

Консоль открывается любой программой, например `picocom -b 115200 /dev/ttyUSB0`.

## 3. Дамп флеша

**Не пропускайте этот шаг.** Из дампа берутся драйверы, корневая ФС, модель детекции и MAC, и только он вернёт
камеру к жизни после неудачной записи.

Подготовьте карту. Нужны таблица MBR и FAT32: exFAT этот U-Boot не читает. Карта стирается, имя устройства
проверьте через `lsblk`:

```sh
sudo parted -s /dev/sdX mklabel msdos mkpart primary fat32 1MiB 100%
sudo mkfs.vfat -F 32 -n DUMP /dev/sdX1
```

Вставьте карту в камеру, прервите загрузку и выполните в U-Boot:

```
sf probe 0
sf read 0xa1000000 0 0x800000
crc32 0xa1000000 0x800000
fatwrite mmc 0:1 0xa1000000 full.bin 0x800000
```

> Пишите именно `sf probe 0`. С дополнительными аргументами команда вешает U-Boot.

Запишите сумму `crc32`. Скопируйте файл с карты в `dump/full.bin` и сверьте, затем разрежьте на части:

```sh
python3 -c "import zlib; print('%08x' % zlib.crc32(open('dump/full.bin','rb').read()))"

dd if=dump/full.bin of=dump/mtd_uboot.bin bs=1K count=256
dd if=dump/full.bin of=dump/mtd_appfs.bin bs=1K skip=2560 count=5056
unsquashfs -d dump/appfs dump/mtd_appfs.bin
```

Сохраните копию `full.bin` где-нибудь ещё. В репозиторий `dump/` не попадает, и выкладывать его не стоит: в нём
MAC, настройки Wi-Fi и привязка к облаку.

## 4. Исходники и инструменты

Рядом должны лежать два каталога:

```
<каталог внутри $HOME>/
  openipc_st426_8m/          этот репозиторий, вместе с core/
  openipc_v851se/
    firmware/                сборка OpenIPC: тулчейн утилит, busybox, dropbear, Docker-образ
    sdk/dl/                  архивы исходников
```

```sh
git clone --recurse-submodules https://github.com/pollstar/openipc_st426_8m.git
mkdir -p openipc_v851se
git clone -b v851se https://github.com/pollstar/openipc_v851se.git openipc_v851se/firmware

# Docker-образ openipc-build:24.04 и тулчейн утилит; первый раз это долго
openipc_v851se/firmware/build.sh

cd openipc_st426_8m
custom/tools/get_sources.sh         # архивы live555, mbedTLS, libsrtp и других
custom/tools/get_toolchain.sh       # тулчейн приложения
custom/tools/get_sdk_libs.sh        # библиотеки Fullhan
```

Тулчейнов два, и это намеренно: приложение собирается soft-float вместе с библиотеками Fullhan, утилиты —
hard-float. Почему — [doc/stock-firmware.md](doc/stock-firmware.ru.md#тулчейны-и-abi).

## 5. Сборка

```sh
# библиотеки, которые входят в приложение
custom/tools/build_live555.sh       # RTSP
custom/tools/build_webrtc.sh        # WebRTC
custom/tools/build_aacenc.sh        # AAC для микрофона

# утилиты для карты
custom/tools/build_static.sh        # busybox, dropbear
custom/tools/build_jsonfilter.sh    # нужен HTTP API
custom/tools/build_mdnsd.sh         # http://<имя камеры>.local

# файлы вендора из dump/appfs
custom/tools/get_drivers.sh         # модули ядра, прошивка ARC, Wi-Fi
custom/tools/get_model.sh           # модель детекции людей
custom/tools/get_sensor.sh          # заводские профили картинки
custom/tools/get_voices.sh          # голосовые подсказки: en, zh или tone

# само приложение
custom/tools/build.sh

# загрузочные файлы: boot.scr и uRamdisk_prod
python3 custom/boot/get_rootfs.py dump/full.bin rootfs
custom/boot/build.sh rootfs custom/boot/out
```

Всё, кроме `build.sh`, делается один раз. Результат — в `custom/app/out/sd/custom/` и `custom/boot/out/`.

`get_drivers.sh` сверяет контрольные суммы. Если они не сошлись, у вашей камеры другая версия прошивки, и модули
могут повести себя иначе.

Что включено в приложение, показывает `custom/tools/build.sh core-info`, ключи `FEAT_*` — в
[custom/app/board.mk](custom/app/board.mk). `custom/tools/build.sh clean` удаляет только объектные файлы и `vrec`.

## 6. Доступ

Сделайте это до раскладки карты: без ключа или пароля на камеру потом не зайти. Пользователь — `admin`, нужен
хотя бы один способ.

```sh
# ключ
ssh-keygen -t ed25519 -f ~/.ssh/ipcam
cp ~/.ssh/ipcam.pub custom/sd/etc/authorized_keys

# пароль: вписать полученный хеш в shadow.add
cp custom/sd/etc/shadow.add.sample custom/sd/etc/shadow.add
openssl passwd -6
```

Оба файла в `.gitignore`. Псевдоним для `~/.ssh/config`, дальше в командах используется он:

```
Host st426
    HostName <адрес камеры>
    User admin
    IdentityFile ~/.ssh/ipcam
    IdentitiesOnly yes
```

## 7. Карта

> **`mksd.sh` стирает карту целиком.** Имя устройства проверьте через `lsblk`.

```sh
sudo custom/tools/mksd.sh /dev/sdX
```

Скрипт создаёт два раздела FAT32: `CAMSYS` (система, 1 ГиБ) и `CAMREC` (записи), и раскладывает `custom/`.
Примонтируйте `CAMSYS` и доделайте вручную:

1. Скопируйте в **корень** раздела `custom/boot/out/boot.scr` и `custom/boot/out/uRamdisk_prod`.
2. В `custom/etc/net.conf` впишите `MAC` своей камеры и имя в `HOSTNAME`. Заводской MAC узнаётся на
   камере, команда — в разделе 8. Пока его нет, камера при каждой загрузке будет получать новый адрес. Здесь же Wi-Fi, часовой пояс и порты; все ключи — в
   [net.conf.sample](https://github.com/pollstar/ipcam-core/blob/master/runtime/etc/net.conf.sample).
3. Создайте `custom/app/vrec.conf` со строкой `rtsp_auth=имя:пароль`. Без неё поток RTSP открыт всем в сети. Если
   камера висит вверх ногами, добавьте `rotate=1`.

Ход моторов камера возьмёт из своих заводских настроек сама.

Повторный запуск `mksd.sh` сохраняет прежний системный раздел в `custom/app/out/sd_backup/`, но на карту кладёт
файлы из репозитория поверх: пункты 1 и 2 придётся повторить. Обновить файлы на вынутой карте без разметки:
`custom/tools/deploy.sh --local <точка монтирования CAMSYS>/custom`. `net.conf` при этом тоже заменится.

## 8. Первый запуск, без записи во флеш

Вставьте карту, подключите сеть кабелем, прервите загрузку и выполните в U-Boot:

```
fatload mmc 0:1 0xa1000000 boot.scr
source 0xa1000000
```

Камера загрузит своё окружение один раз: после перезагрузки снова стартует заводская прошивка. В консоли
появится строка `ST426 OWN rcS`. Адрес камеры посмотрите в роутере.

При самом первом запуске SSH может молчать около двух минут: ядро набирает случайные числа. Это не зависание.

Узнайте заводской MAC и впишите его в `MAC=` файла `/mnt/sdcard/custom/etc/net.conf`:

```sh
ssh st426 'mkdir -p /tmp/f; mount -t jffs2 -o ro /dev/mtdblock3 /tmp/f; grep ^mac= /tmp/f/mac.conf; umount /tmp/f'
```

Пройдите [проверку](#10-проверка). Пока она не прошла, к следующему разделу не переходите.

## 9. Автозагрузка

Чтобы камера сама выбирала карту, нужно один раз изменить `bootcmd` в настройках U-Boot.

> **Опасная операция.** Запись идёт в раздел загрузчика. Если она прервётся, камеру оживит только программатор.
> Убедитесь, что дамп этой камеры сохранён и питание надёжное. Команда `saveenv` в U-Boot не поможет: она молча
> ничего не пишет.

Камера должна быть загружена с карты, как в разделе 8.

```sh
# снять раздел загрузчика и подготовить новый
ssh st426 '/tmp/bin/base64 /dev/mtd0' | base64 -d > mtd0.bin
cmp mtd0.bin dump/mtd_uboot.bin              # должны совпасть, иначе разобраться почему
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

Перезагрузите камеру: с картой должно подняться своё окружение, без карты — заводское. Как устроена развилка —
[custom/boot/README.md](custom/boot/README.ru.md).

## 10. Проверка

```sh
md5sum custom/app/out/sd/custom/app/vrec
ssh st426 'md5sum /mnt/sdcard/custom/app/vrec; tail -20 /tmp/app.log; cat /tmp/vrec.json'
```

Суммы должны совпасть, в `vrec.json` должно быть `"state":"running"` и `fps` около 25.

- страница: `http://<HOSTNAME>.local/` или по адресу камеры;
- поток: `rtsp://имя:пароль@<адрес камеры>/stream`;
- на странице есть живое видео, стрелки поворачивают камеру, в архиве появляются записи.

Остановить и запустить приложение (остановка занимает около 6 с):

```sh
ssh st426 'sh /mnt/sdcard/custom/app/run.sh stop'
ssh st426 '. ~/.profile; sh /mnt/sdcard/custom/app/run.sh restart'
```

Не снимайте `vrec` и `wdog` через `kill -9`: без `wdog` камера перезагрузится примерно через 35 с.

## 11. Обновление по SSH

```sh
custom/tools/build.sh
custom/tools/deploy.sh -r admin@st426 app/vrec                 # только приложение
custom/tools/deploy.sh admin@st426 svc/wifi.sh start.local.sh  # отдельные файлы
custom/tools/deploy.sh admin@st426                             # всё
```

Пути указываются относительно `custom/` на карте. `-r` перезапускает приложение: запись и просмотр прерываются
на несколько секунд. Изменения в `start.sh`, `start.local.sh`, `wdog` и драйверах вступают в силу после
перезагрузки.

`etc/net.conf` и `etc/authorized_keys`, которые на камере уже есть, при полной заливке не трогаются. Чтобы заменить
их, укажите файл явно. `etc/shadow.add` (пароль) заменяется всегда.

`scp` с камерой не работает, один файл передаётся так: `ssh st426 'cat > /путь' < файл`.

**Правка общего кода.** Собрать с рабочей копией `ipcam-core`: `CORE=$HOME/ipcam-core custom/tools/build.sh`.
Перейти на новую версию подмодуля: `git submodule update --remote core`, затем закоммитить `core`.

## 12. Несколько камер

Сборка одна на `st426` и `st515`: те же `vrec`, драйверы, `boot.scr` и `uRamdisk_prod`. Своё у каждой камеры только
на карте:

| Файл в `custom/` на карте | Что своё |
|---|---|
| `etc/net.conf` | `MAC`, `HOSTNAME`, Wi-Fi |
| `etc/authorized_keys` | ключ для входа |
| `app/vrec.conf` | ход моторов, `rotate`, пароль RTSP |

> **Не копируйте `vrec.conf` с одной камеры на другую.** Ход по горизонтали у `st426` 8000 шагов, у `st515` — 2770, а
> концевиков нет: с чужим значением мотор бьёт в упор. С одинаковым `MAC` две камеры получат один адрес.

## 13. Откат

| Что случилось | Что делать |
|---|---|
| Новая сборка `vrec` не работает | вернуться на прежний коммит, `git submodule update --init core`, собрать, залить `app/vrec` |
| Не стартует своё окружение | создать на карте файл `custom/disable`: `start.sh` не запустится. Сети и SSH тогда тоже нет, доступ только через UART |
| Нужна заводская прошивка | выключить камеру и вынуть карту. В ней открыт вендорский доступ, не оставляйте такую камеру в общей сети |
| Вернуть заводской `bootcmd` | записать `dump/mtd_uboot.bin` через `flashcp`, как в разделе 9 |
| Камера не грузится совсем | программатор и полный дамп **этой** камеры |

## 14. Частые ошибки

| Сообщение или признак | Причина |
|---|---|
| `GLIBC_2.34 not found` | компилятор запущен на хосте; собирать через `custom/tools/build.sh` |
| `нет образа openipc-build:24.04` | собрать образ, раздел 4 |
| `не найден ipcam-core` | `git submodule update --init core` или задать `CORE=<путь>` |
| `не найден openipc_v851se` | нет соседнего каталога из раздела 4; другое место — `V851=<путь>` |
| `нет live555 в …`, `нет mbedTLS и libsrtp в …` | не выполнены `build_live555.sh`, `build_webrtc.sh` |
| `uses VFP register arguments` | в `vrec` попала библиотека hard-float |
| `нет bin/jsonfilter в источниках` | не выполнен `build_jsonfilter.sh` |
| После загрузки с новой карты SSH молчит около 2 минут | нормально только в первый раз: ядро набирает энтропию |
