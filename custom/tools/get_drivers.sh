#!/bin/sh
# Раскладывает для карты стоковые файлы в custom/app/out/sd/custom:
#   driver/   модули ядра и прошивка ARC
#   wifi/     модуль Wi-Fi (прошивка чипа внутри него) и wpa_supplicant, wpa_cli, hostapd
#
#   custom/tools/get_drivers.sh [appfs]     взять из распакованного appfs (по умолчанию dump/appfs)
#   custom/tools/get_drivers.sh --check     только проверить, что уже готово
#
# Дальше их забирает custom/tools/deploy.sh, а модули грузит local_early (custom/sd/start.local.sh).
# Нужны на карте, потому что при загрузке «карта → своё» appfs не монтируется и /usr/app пуст.
#
# Источник — распакованный appfs своей камеры. Модули из OpenIPC не подходят: у них другой
# vermagic (doc/stock-firmware.md → «Стоковые модули ядра»). В git вендорские бинарники не идут, поэтому
# состав закреплён контрольными суммами.
# Нет dump/appfs — распаковать из дампа флеша (appfs: смещение 2560K, длина 5056K):
#   dd if=dump/full.bin of=appfs.bin bs=1K skip=2560 count=5056 && unsquashfs -d dump/appfs appfs.bin
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$PROJ/custom/app/out/sd/custom

sums() { [ "$1" = driver ] && echo "$PROJ/custom/tools/drivers.sha256" || echo "$PROJ/custom/tools/$1.sha256"; }

if [ "${1:-}" = --check ]; then
    for d in driver wifi; do
        [ -d "$OUT/$d" ] && ( cd "$OUT/$d" && sha256sum --quiet -c "$(sums $d)" ) \
            || { echo "$d: файлов нет или суммы не сходятся: запустите $0" >&2; exit 1; }
        echo "готово: $OUT/$d"
    done
    exit 0
fi

SRC=${1:-$PROJ/dump/appfs}
for d in driver wifi; do
    [ -d "$SRC/$d" ] || { echo "нет каталога $SRC/$d (как получить — в шапке скрипта)" >&2; exit 1; }
    # Сверяем до копирования: чужой модуль не должен попасть на карту.
    ( cd "$SRC/$d" && sha256sum --quiet -c "$(sums $d)" )
done
for d in driver wifi; do
    mkdir -p "$OUT/$d"
    while read -r _sum f; do
        cp "$SRC/$d/$f" "$OUT/$d/$f"
    done < "$(sums $d)"
    echo "готово: $OUT/$d"
done
