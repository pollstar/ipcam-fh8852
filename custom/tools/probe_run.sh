#!/bin/sh
# Заливает пробник видеотракта на камеру и запускает его.
#
#   custom/tools/probe_run.sh [хост]      по умолчанию st426 (см. ~/.ssh/config)
#
# Пробник линкуется с библиотеками MPP и musl из тулчейна, а на камере их нет: стоковый
# rootfs — uClibc, загрузчика /lib/ld-musl-arm.so.1 там тоже нет. Поэтому и библиотеки,
# и загрузчик кладём на карту, а бинарник запускаем, вызывая загрузчик явно:
#   ./lib/libc.so --library-path <каталог> ./firstframe
# (в musl загрузчик и libc — один и тот же файл). Стоковый rootfs при этом не трогаем:
# ничего не подкладываем в /lib, всё живёт на карте в /mnt/sdcard/probe.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
HOST=${1:-st426}
DIR=/mnt/sdcard/probe

BIN=$PROJ/custom/app/out/build/firstframe
LIB=$PROJ/custom/app/sdk/lib
SYSROOT=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot/arm-openipc-linux-musleabi/sysroot

[ -f "$BIN" ] || { echo "нет $BIN: соберите custom/tools/build.sh firstframe" >&2; exit 1; }
[ -f "$LIB/libdsp.so" ] || { echo "нет библиотек SDK: custom/tools/get_sdk_libs.sh" >&2; exit 1; }

echo "== заливаю на $HOST:$DIR"
ssh "$HOST" "mkdir -p $DIR/lib"
# Только то, что пробнику нужно: libdsp (VENC/VPSS/SYS) + libvmm (видеопамять) + musl.
scp -q "$LIB/libdsp.so" "$LIB/libvmm.so" "$SYSROOT/lib/libc.so" "$HOST:$DIR/lib/"
scp -q "$BIN" "$HOST:$DIR/"

echo "== запускаю"
ssh "$HOST" "cd $DIR && ./lib/libc.so --library-path $DIR/lib ./firstframe"
