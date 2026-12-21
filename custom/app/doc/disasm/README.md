# Разбор бинарников (вне репозитория)

Каталог намеренно исключён из git: вендорский код без лицензии, 55 МБ.
Файлы восстанавливаются из камеры и из `custom/app/sdk/lib` — см. ниже.

| файл | что это | откуда |
|---|---|---|
| `ipcam-stock.bin` | стоковое приложение, статическое, **с символами** (11951 функция) | `/usr/app/bin/ipcam.lzma` на камере, `lzma -d` |
| `ipcam-stock.txt` | его дизассемблирование, 1.1 млн строк | `objdump -dC ipcam-stock.bin` |
| `ispcore.txt` | наша `libispcore.so` V1.1.0.P12 | `custom/app/sdk/lib` |
| `libisp.txt` | наша `libisp.so` | то же |
| `isp_ioctl.txt` | `isp.ko`, таблица из 95 команд типа `'i'` | модуль с камеры |
| `isp.ko` | сам модуль ISP | `/usr/app/driver/isp.ko` на камере |
| `isp_ko.txt` | его дизассемблирование — обработчики команд целиком | `objdump -d isp.ko` |
| `mp.txt` | `libdsp.so` (VENC/VPSS/SYS) | `custom/app/sdk/lib` |
| `again_tbl.txt` | таблица усиления сенсора | снято со стока |

## Как снять заново

```sh
# стоковое приложение с камеры
ssh st426 'cp /usr/app/bin/ipcam.lzma /tmp/ && cd /tmp && lzma -d ipcam.lzma'
scp st426:/tmp/ipcam custom/app/doc/disasm/ipcam-stock.bin

# дизассемблирование (тулчейн живёт только в контейнере)
docker run --rm --user "$(id -u):$(id -g)" -e HOME="$HOME" -v "$HOME:$HOME" -w "$PWD" \
  openipc-build:24.04 bash -c \
  'toolchain/arm-openipc-linux-musleabi_sdk-buildroot/bin/arm-openipc-linux-musleabi-objdump \
   -dC custom/app/doc/disasm/ipcam-stock.bin' > custom/app/doc/disasm/ipcam-stock.txt
```

## Зачем он нужен

Сток работает с тем же драйвером, что и мы, но собран с ISP **V1.1.1 17.0.x**,
тогда как наши библиотеки — **V1.1.0.P12**. Отсюда все расхождения номеров
`ioctl` и формул. Символы в стоке сохранились, поэтому он служит образцом:
любую нашу функцию можно сличить с её рабочим аналогом.

Выводы по разбору — в `custom/app/doc/fullhan-api.md`.
