#!/bin/sh
# Раскладывает библиотеки MPP Fullhan в custom/app/sdk/lib.
#
#   custom/tools/get_sdk_libs.sh          скачать (если ещё нет) и сверить контрольные суммы
#   custom/tools/get_sdk_libs.sh --check  только проверить, что уже готово
#
# Вендорский тарболл SDK публично не выложен, но OpenIPC держит готовые бинарники прямо
# в репозитории firmware (в .mk пусто и в SITE, и в VERSION — пакет ставит свои files/).
# Качаем разреженной выкачкой: нужен один каталог, а не весь репозиторий.
#
# Эти 19 .so — единственный источник API MPP: в стоковом appfs нет ни одной библиотеки,
# весь MPP статически влинкован в ipcam. Подробности — custom/app/doc/fullhan-api.md.
#
# В git библиотеки не идут (как и тулчейн): 1.9 МБ вендорских бинарников, которые
# воспроизводимо качаются по закреплённому коммиту.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
DIR=$PROJ/custom/app/sdk/lib
SUMS=$PROJ/custom/tools/sdk_lib.sha256

REPO=https://github.com/OpenIPC/firmware
# Закреплено на коммит: вендорские бинарники меняться не должны, а если поменяются —
# сверка сумм это покажет, и разбор в fullhan-api.md надо будет перепроверить.
COMMIT=bd87cd7138807d96d7b084bc78f49b64ff387aa9
SUBDIR=general/package/fullhan-osdrv-fh8852v200/files/lib

ready() {
    [ -d "$DIR" ] || return 1
    ( cd "$DIR" && sha256sum -c "$SUMS" >/dev/null 2>&1 )
}

if ready; then
    echo "библиотеки SDK готовы: $DIR ($(ls "$DIR"/*.so | wc -l) шт.)"
    exit 0
fi
[ "${1:-}" = --check ] && { echo "библиотек SDK нет или суммы не сходятся: запустите $0" >&2; exit 1; }

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

echo "== качаю библиотеки MPP из OpenIPC/firmware ($SUBDIR)"
cd "$TMP"
git init -q .
git remote add origin "$REPO"
git config core.sparseCheckout true
echo "$SUBDIR/*" > .git/info/sparse-checkout
git fetch -q --depth 1 origin "$COMMIT"
git checkout -q FETCH_HEAD

mkdir -p "$DIR"
cp "$TMP/$SUBDIR"/*.so "$DIR"/

echo "== сверяю контрольные суммы"
cd "$DIR"
sha256sum -c "$SUMS"

echo "готово: $DIR"
