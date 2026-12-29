[English](README.md) | **Русский**

# Автозагрузка «карта → своё, нет карты → сток»

Механизм, при котором камера с подготовленной картой грузит наше окружение (без стокового
ipcam и вендорских дыр), а без карты — чистый сток. Работает сам, без UART. Полное описание и
обоснование — [doc/stock-firmware.md](../../doc/stock-firmware.ru.md), раздел «Загрузка». Пошаговая установка —
[BUILD.md](../../BUILD.ru.md).

## Как это устроено

1. **U-Boot env (`bootcmd`)** указывает пробовать `boot.scr` с карты, иначе — сток:
   `fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000; bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000`
2. **`boot.scr`** (из `boot.cmd`): грузит стоковое ядро из NOR + наш `uRamdisk_prod` с карты.
3. **`uRamdisk_prod`**: стоковый rootfs + наш `rcS` (вместо стокового запускает `custom/start.sh`,
   не трогает `ipcam`). `/init` остаётся стоковым busybox (login на ttyS0 жив).

## Файлы

- `boot.cmd` — исходник `boot.scr`. БЕЗ `#`-комментариев (U-Boot их не понимает) и без `&&`.
- `rcS` — наш `/etc/init.d/rcS`, кладётся в initramfs вместо стокового.
- `get_rootfs.py <дамп> <каталог>` — достаёт стоковый rootfs из дампа флеша.
- `build.sh <rootfs> [out]` — собирает `boot.scr` и `uRamdisk_prod` в `out/`.
- `write_env.py` / `write_env.sh` — запись `bootcmd` в env флеша из Linux (НЕ `saveenv`).

## Сборка и установка

```sh
# 1. достать стоковый rootfs из дампа флеша (один раз)
python3 custom/boot/get_rootfs.py dump/full.bin rootfs

# 2. собрать образы
custom/boot/build.sh rootfs custom/boot/out

# 3. положить на КОРЕНЬ карты (mmc 0:1, рядом с custom/)
cp custom/boot/out/boot.scr custom/boot/out/uRamdisk_prod <карта>/

# 4. записать bootcmd в env (один раз; mtd0 = раздел U-Boot, есть дамп-страховка)
#    см. write_env.sh
```

## Драйверы

`appfs` в этой ветке не монтируется, `/usr/app` пуст, поэтому стоковые `.ko` и
`rtthread_arc.bin` лежат на карте в `custom/driver/`. Грузит их `load_drivers` из
`custom/sd/start.local.sh` (`local_early`) в порядке стокового `load_driver.sh`, последним —
`bgm.ko`. Положить на карту:

```sh
custom/tools/get_drivers.sh              # из dump/appfs, со сверкой sha256
custom/tools/deploy.sh admin@st426       # или --local на вынутую карту
```

Wi-Fi — в `custom/wifi/`: `atbm603x_comb_wifi.ko` (прошивка чипа внутри модуля, отдельного файла нет) и стоковые
`wpa_supplicant`, `wpa_cli`, `hostapd`. Модуль грузит тот же `load_drivers`, последним. Библиотеки uClibc для
программ есть в самом initramfs.

## Откат

- Вынуть карту → камера грузится в сток (bootcmd пробует boot.scr, не находит → сток).
- Вернуть стоковый bootcmd: `flashcp` обратно `dump/mtd_uboot.bin`.
- Полный откат флеша: программатор и полный дамп этой камеры.
