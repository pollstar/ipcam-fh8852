#!/bin/sh
# Who references a string: search by substring via Ghidra (headless).
#
#   custom/tools/ghidra_xrefs.sh <file> <substring> [substring...]
#
# Prints the strings found and the functions that reference them. Handy
# when you need to understand which code prints a particular message — which the
# disassembly does not show: the strings lie under labels (.LC55), and
# objdump shows only the relocation, without the text.
#
# Note: Ghidra has its own addresses (it applies a load base), they do not
# match the object offsets of objdump. Compare by names.
set -eu

GHIDRA=${GHIDRA:-/opt/ghidra_11.3.1_PUBLIC}
BIN=${1:?path to the binary is required}
shift

[ -x "$GHIDRA/support/analyzeHeadless" ] || {
	echo "no $GHIDRA/support/analyzeHeadless; set GHIDRA=" >&2
	exit 1
}

TOOLS=$(cd "$(dirname "$0")" && pwd)
PROJ=$(mktemp -d)
trap 'rm -rf "$PROJ"' EXIT

"$GHIDRA/support/analyzeHeadless" "$PROJ" xrefs \
	-import "$BIN" -processor ARM:LE:32:v7 \
	-scriptPath "$TOOLS" -postScript Xrefs.java "$@" \
	2>&1 | grep -E "STRING|   <-|ERROR" || true
