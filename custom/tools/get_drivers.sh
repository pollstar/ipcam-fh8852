#!/bin/sh
# Раскладывает стоковые модули ядра и прошивку ARC для карты: custom/app/out/sd/custom/driver.
#
#   custom/tools/get_drivers.sh [каталог]   взять из каталога (по умолчанию dump/appfs/driver)
#   custom/tools/get_drivers.sh --check     только проверить, что уже готово
#
# Дальше их забирает custom/tools/deploy.sh, а грузит local_early (custom/sd/start.local.sh).
# Нужны на карте, потому что при загрузке «карта → своё» appfs не монтируется и /usr/app пуст.
#
# Источник — распакованный appfs своей камеры. Модули из OpenIPC не подходят: у них другой
# vermagic (README → «Стоковые модули ядра»). В git вендорские бинарники не идут, поэтому
# состав закреплён контрольными суммами.
# Нет dump/appfs — распаковать из дампа флеша (appfs: смещение 2560K, длина 5056K):
#   dd if=dump/full.bin of=appfs.bin bs=1K skip=2560 count=5056 && unsquashfs -d dump/appfs appfs.bin
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
DIR=$PROJ/custom/app/out/sd/custom/driver
SUMS=$PROJ/custom/tools/drivers.sha256

if [ "${1:-}" = --check ]; then
    [ -d "$DIR" ] && ( cd "$DIR" && sha256sum --quiet -c "$SUMS" ) \
        || { echo "модулей нет или суммы не сходятся: запустите $0" >&2; exit 1; }
    echo "модули готовы: $DIR"
    exit 0
fi

SRC=${1:-$PROJ/dump/appfs/driver}
[ -d "$SRC" ] || { echo "нет каталога $SRC (как получить — в шапке скрипта)" >&2; exit 1; }
# Сверяем до копирования: чужой модуль не должен попасть на карту.
( cd "$SRC" && sha256sum --quiet -c "$SUMS" )

mkdir -p "$DIR"
while read -r _sum f; do
    cp "$SRC/$f" "$DIR/$f"
done < "$SUMS"
echo "готово: $DIR"
