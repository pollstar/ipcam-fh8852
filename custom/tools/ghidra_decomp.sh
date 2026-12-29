#!/bin/sh
# Decompiling a vendor module or library into C with Ghidra (headless).
#
#   custom/tools/ghidra_decomp.sh <file> <output.c> [function name...]
#
# Without function names it decompiles EVERYTHING — for isp.ko that is long and bulky,
# so names should almost always be given.
#
# Note: Ghidra has its own addresses (it applies a load base), they do not
# match the object offsets of objdump. Compare by names.
set -eu

GHIDRA=${GHIDRA:-/opt/ghidra_11.3.1_PUBLIC}
BIN=${1:?path to the binary is required}
OUT=${2:?path to the output .c is required}
shift 2

[ -x "$GHIDRA/support/analyzeHeadless" ] || {
	echo "no $GHIDRA/support/analyzeHeadless; set GHIDRA=" >&2
	exit 1
}

TOOLS=$(cd "$(dirname "$0")" && pwd)
PROJ=$(mktemp -d)
trap 'rm -rf "$PROJ"' EXIT

"$GHIDRA/support/analyzeHeadless" "$PROJ" decomp \
	-import "$BIN" -processor ARM:LE:32:v7 \
	-scriptPath "$TOOLS" -postScript Decomp.java "$OUT" "$@" \
	2>&1 | grep -E "functions done|ERROR|failed:" || true

echo "done: $OUT"
