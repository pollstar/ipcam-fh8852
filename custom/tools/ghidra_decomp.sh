#!/bin/sh
# Декомпиляция вендорского модуля или библиотеки в Си через Ghidra (headless).
#
#   custom/tools/ghidra_decomp.sh <файл> <выход.c> [имя функции...]
#
# Без имён функций декомпилирует ВСЕ — для isp.ko это долго и объёмно,
# поэтому почти всегда имена стоит задавать.
#
# Внимание: адреса у Ghidra свои (она применяет базу загрузки), с
# объектными смещениями objdump они не совпадают. Сверять по именам.
set -eu

GHIDRA=${GHIDRA:-/opt/ghidra_11.3.1_PUBLIC}
BIN=${1:?нужен путь к бинарнику}
OUT=${2:?нужен путь к выходному .c}
shift 2

[ -x "$GHIDRA/support/analyzeHeadless" ] || {
	echo "нет $GHIDRA/support/analyzeHeadless; задайте GHIDRA=" >&2
	exit 1
}

TOOLS=$(cd "$(dirname "$0")" && pwd)
PROJ=$(mktemp -d)
trap 'rm -rf "$PROJ"' EXIT

"$GHIDRA/support/analyzeHeadless" "$PROJ" decomp \
	-import "$BIN" -processor ARM:LE:32:v7 \
	-scriptPath "$TOOLS" -postScript Decomp.java "$OUT" "$@" \
	2>&1 | grep -E "готово функций|ERROR|не удалось" || true

echo "готово: $OUT"
