#!/bin/sh
# Lays out the Fullhan MPP libraries into custom/app/sdk/lib.
#
#   custom/tools/get_sdk_libs.sh          download (if not there yet) and verify checksums
#   custom/tools/get_sdk_libs.sh --check  only check what is already prepared
#
# The vendor SDK tarball is not publicly available, but OpenIPC keeps ready binaries right
# in the firmware repository (in the .mk both SITE and VERSION are empty — the package installs its own files/).
# We download with a sparse checkout: one directory is needed, not the whole repository.
#
# These 19 .so files are the only source of the MPP API: the stock appfs has not a single library,
# all of MPP is statically linked into ipcam. Details — custom/app/doc/fullhan-api.md.
#
# The libraries do not go into git (nor does the toolchain): 1.9 MB of vendor binaries that
# are reproducibly downloaded at a pinned commit.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
DIR=$PROJ/custom/app/sdk/lib
SUMS=$PROJ/custom/tools/sdk_lib.sha256

REPO=https://github.com/OpenIPC/firmware
# Pinned to a commit: vendor binaries should not change, and if they do —
# the checksum verification will show it, and the analysis in fullhan-api.md will have to be rechecked.
COMMIT=bd87cd7138807d96d7b084bc78f49b64ff387aa9
SUBDIR=general/package/fullhan-osdrv-fh8852v200/files/lib

ready() {
    [ -d "$DIR" ] || return 1
    ( cd "$DIR" && sha256sum -c "$SUMS" >/dev/null 2>&1 )
}

if ready; then
    echo "SDK libraries ready: $DIR ($(ls "$DIR"/*.so | wc -l) files)"
    exit 0
fi
[ "${1:-}" = --check ] && { echo "SDK libraries are missing or checksums do not match: run $0" >&2; exit 1; }

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

echo "== downloading MPP libraries from OpenIPC/firmware ($SUBDIR)"
cd "$TMP"
git init -q .
git remote add origin "$REPO"
git config core.sparseCheckout true
echo "$SUBDIR/*" > .git/info/sparse-checkout
git fetch -q --depth 1 origin "$COMMIT"
git checkout -q FETCH_HEAD

mkdir -p "$DIR"
cp "$TMP/$SUBDIR"/*.so "$DIR"/

echo "== verifying checksums"
cd "$DIR"
sha256sum -c "$SUMS"

echo "done: $DIR"
