#!/bin/sh
# Заливка custom/ на карту этой камеры — ROADMAP этап 3.1. Обёртка над общим
# ipcam-core/tools/deploy.sh: задаёт каталоги-источники и пути на камере.
#
#   custom/tools/deploy.sh [-r] <хост> [файл ...]
#
# Файлы указываются относительно корня custom/ на карте: start.sh etc/net.conf app/run.sh ...
# Без списка файлов заливается всё, но etc/net.conf и etc/authorized_keys, которые на камере уже
# есть, не трогаются: MAC и ключ для входа у каждой камеры свои (st426, st515). Чтобы заменить,
# укажите файл явно. На --local это не распространяется: там карта получает файлы из репозитория.
# -r — перезапустить приложение после заливки.
# Что к чему добавляется само (lib/json.sh, bin/jsonfilter, api.d к api) и почему заливка
# идёт tar-потоком в один ssh — в шапке общего скрипта и в ipcam-core/doc/runtime.md.
#
# ВНИМАНИЕ: пока на камере нет SSH (dropbear собирается в 3.1, ставится в 3.2, вендорский
# telnetd заменяется в 4.4), этот скрипт работать не будет — заливка только вынимая карту.
# Разложить то же дерево на карту, смонтированную на ПК:
#   custom/tools/deploy.sh --local /media/<пользователь>/<карта>/custom
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
CORE=${CORE:-$PROJ/core}
[ -f "$CORE/mk/common.mk" ] || { echo "не найден ipcam-core в $CORE: выполните git submodule update --init core или задайте CORE=<путь>" >&2; exit 1; }

# Каталоги-источники сливаются в порядке перечисления (позже — поверх). Общая часть идёт
# первой, своё платы — поверх: так настройки платы перекрывают образцы, а не наоборот.
# У ipcam-core www/, api.d/ и lib/ лежат в корне репозитория, а на карте должны оказаться
# в app/www, app/api.d и lib — поэтому дерево нужной формы собирается здесь, во временном
# каталоге, и подкладывается как ещё один источник.
stage_core=$(mktemp -d)
trap 'rm -rf "$stage_core"' EXIT
mkdir -p "$stage_core/app" "$stage_core/lib"
cp -a "$CORE/www"    "$stage_core/app/www"
cp -a "$CORE/api.d"  "$stage_core/app/api.d"
cp -a "$CORE/lib/."  "$stage_core/lib/"
# runtime: start.sh в корень custom/, run.sh — в app/.
cp -a "$CORE/runtime/start.sh" "$stage_core/start.sh"
cp -a "$CORE/runtime/app/run.sh" "$stage_core/app/run.sh"

# --local: разложить то же дерево на карту, смонтированную на ПК (пока нет SSH).
if [ "${1:-}" = --local ]; then
    [ $# -ge 2 ] || { echo "укажите каталог custom на карте: $0 --local /media/<...>/custom" >&2; exit 2; }
    dest=$2
    [ -d "$(dirname "$dest")" ] || { echo "нет $(dirname "$dest"): карта не смонтирована?" >&2; exit 1; }
    mkdir -p "$dest"
    for d in "$stage_core" "$PROJ/custom/sd" "$APP/out/sd/custom"; do
        [ -d "$d" ] && cp -a "$d/." "$dest/"
    done
    sync
    echo "разложено в $dest:"
    (cd "$dest" && find . -type f | sed 's|^\./|  |')
    exit 0
fi

# SD_SRC — источники; SD_DEST — куда на камере; SD_MOUNT — точка монтирования карты,
# её наличие общий скрипт проверяет перед заливкой (README → разметка карты).
# out/sd/custom — результат build_static.sh и build_jsonfilter.sh (bin/) и сборки
# приложения (app/vrec): у Makefile и у скриптов сборки корень карты — out/sd/custom.
SD_SRC="$stage_core $PROJ/custom/sd $APP/out/sd/custom" \
SD_DEST=/mnt/sdcard/custom \
SD_MOUNT=/mnt/sdcard \
SD_USER=root \
SD_KEEP="etc/net.conf etc/authorized_keys" \
    exec sh "$CORE/tools/deploy.sh" "$@"
