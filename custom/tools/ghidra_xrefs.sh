#!/bin/sh
# Кто ссылается на строку: поиск по подстроке через Ghidra (headless).
#
#   custom/tools/ghidra_xrefs.sh <файл> <подстрока> [подстрока...]
#
# Печатает найденные строки и функции, которые на них ссылаются. Удобно,
# когда надо понять, какой код печатает конкретное сообщение, — а по
# дизассемблеру этого не видно: строки лежат под метками (.LC55), и
# objdump показывает только релокацию, без текста.
#
# Внимание: адреса у Ghidra свои (она применяет базу загрузки), с
# объектными смещениями objdump они не совпадают. Сверять по именам.
set -eu

GHIDRA=${GHIDRA:-/opt/ghidra_11.3.1_PUBLIC}
BIN=${1:?нужен путь к бинарнику}
shift

[ -x "$GHIDRA/support/analyzeHeadless" ] || {
	echo "нет $GHIDRA/support/analyzeHeadless; задайте GHIDRA=" >&2
	exit 1
}

TOOLS=$(cd "$(dirname "$0")" && pwd)
PROJ=$(mktemp -d)
trap 'rm -rf "$PROJ"' EXIT

"$GHIDRA/support/analyzeHeadless" "$PROJ" xrefs \
	-import "$BIN" -processor ARM:LE:32:v7 \
	-scriptPath "$TOOLS" -postScript Xrefs.java "$@" \
	2>&1 | grep -E "СТРОКА|   <-|ERROR" || true
