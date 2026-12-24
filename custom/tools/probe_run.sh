#!/bin/sh
# Заливает пробник видеотракта на камеру и запускает его.
#
#   custom/tools/probe_run.sh [пробник] [хост] [-- аргументы пробнику...]
#
# Пробник   — firstframe (кодер) или viprobe (захват); по умолчанию firstframe.
# Хост      — имя из ~/.ssh/config, по умолчанию st426.
#
#   custom/tools/probe_run.sh                       кодер, на st426
#   custom/tools/probe_run.sh viprobe               захват
#   custom/tools/probe_run.sh viprobe st426 -- --upscale   захват + апскейл-канал
#
# Пробник линкуется с библиотеками MPP и musl из тулчейна, а на камере их нет: стоковый
# rootfs — uClibc, загрузчика /lib/ld-musl-arm.so.1 там тоже нет. Поэтому и библиотеки,
# и загрузчик кладём на карту, а бинарник запускаем, вызывая загрузчик явно:
#   ./lib/libc.so --library-path <каталог> ./<пробник>
# (в musl загрузчик и libc — один и тот же файл). Стоковый rootfs при этом не трогаем:
# ничего не подкладываем в /lib, всё живёт на карте в /mnt/sdcard/probe.
#
# Какие .so везти — зависит от пробника: тащить все 19 на тесную карту незачем, но и
# угадывать нельзя, поэтому список берём из самого бинарника (DT_NEEDED).
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)

PROBE=firstframe
HOST=st426
# Первые два позиционных аргумента, если они не начинаются с "--".
case "${1:-}" in ""|--) ;; *) PROBE=$1; shift ;; esac
case "${1:-}" in ""|--) ;; *) HOST=$1; shift ;; esac
[ "${1:-}" = "--" ] && shift || true
ARGS="$*"

DIR=/mnt/sdcard/probe
BIN=$PROJ/custom/app/out/build/$PROBE
LIB=$PROJ/custom/app/sdk/lib
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
SYSROOT=$SDK/arm-openipc-linux-musleabi/sysroot
READELF=$SDK/bin/arm-openipc-linux-musleabi-readelf

[ -f "$BIN" ] || { echo "нет $BIN: соберите custom/tools/build.sh $PROBE" >&2; exit 1; }
[ -f "$LIB/libdsp.so" ] || { echo "нет библиотек SDK: custom/tools/get_sdk_libs.sh" >&2; exit 1; }

# Что именно требует этот бинарник. readelf из тулчейна не запускается на хосте
# (нужен GLIBC 2.38), поэтому зовём его в том же контейнере, что и сборку.
IMAGE=${IMAGE:-openipc-build:24.04}
NEEDED=$(docker run --rm --user "$(id -u):$(id -g)" -e HOME="$HOME" \
            -v "$HOME:$HOME" -w "$PROJ" "$IMAGE" \
            "$READELF" -dW "$BIN" \
         | sed -n 's/.*NEEDED.*\[\(lib[^]]*\.so\)\].*/\1/p')

echo "== пробник $PROBE, библиотеки: $(echo "$NEEDED" | tr '\n' ' ')"

echo "== заливаю на $HOST:$DIR"
ssh "$HOST" "mkdir -p $DIR/lib"

# libc.so у нас своя (musl из тулчейна), остальное — из sdk/lib.
for so in $NEEDED; do
    if [ "$so" = "libc.so" ]; then
        scp -q "$SYSROOT/lib/libc.so" "$HOST:$DIR/lib/"
    elif [ -f "$LIB/$so" ]; then
        scp -q "$LIB/$so" "$HOST:$DIR/lib/"
    else
        echo "не нашлось $so ни в $LIB, ни в sysroot" >&2
        exit 1
    fi
done
scp -q "$BIN" "$HOST:$DIR/"

echo "== запускаю"
# Переменные окружения для пробника: ssh выполняет команду напрямую, своё окружение
# не передаёт. Пробрасываем явно те, что нужны для отладки (ISP_SHIM_VERBOSE и т.п.).
ENVS=
for v in ISP_SHIM_VERBOSE ISP_SHIM_MMAP ISP_SHIM_ALL ISP_SHIM_DUMP_VMM ISP_SHIM_FIX_VMM ISP_SHIM_NO_REGMAP ISP_SHIM_TRACE_INIT ISP_SHIM_TRACE_TBL ISP_SHIM_ALLOC ISP_SHIM_MODE3 ISP_NO_REGS VPSS_TRACE; do
    eval "val=\${$v-}"
    [ -n "$val" ] && ENVS="$ENVS $v=$val"
done

ssh "$HOST" "cd $DIR &&$ENVS ./lib/libc.so --library-path $DIR/lib ./$PROBE $ARGS"
