#!/bin/sh
# Lays out stock files for the SD card into custom/app/out/sd/custom:
#   driver/   kernel modules and ARC firmware
#   wifi/     Wi-Fi module (the chip firmware is inside it) and wpa_supplicant, wpa_cli, hostapd
#
#   custom/tools/get_drivers.sh [appfs]     take from the unpacked appfs (default dump/appfs)
#   custom/tools/get_drivers.sh --check     only check what is already prepared
#
# From there custom/tools/deploy.sh picks them up, and local_early (custom/sd/start.local.sh) loads the modules.
# Needed on the card because on "SD card → own" boot appfs is not mounted and /usr/app is empty.
#
# The source is the unpacked appfs of one's own camera. Modules from OpenIPC do not fit: they have a different
# vermagic (doc/stock-firmware.md → "Stock kernel modules"). Vendor binaries do not go into git, so
# the set is pinned by checksums.
# No dump/appfs — unpack it from a flash dump (appfs: offset 2560K, length 5056K):
#   dd if=dump/full.bin of=appfs.bin bs=1K skip=2560 count=5056 && unsquashfs -d dump/appfs appfs.bin
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$PROJ/custom/app/out/sd/custom

sums() { [ "$1" = driver ] && echo "$PROJ/custom/tools/drivers.sha256" || echo "$PROJ/custom/tools/$1.sha256"; }

if [ "${1:-}" = --check ]; then
    for d in driver wifi; do
        [ -d "$OUT/$d" ] && ( cd "$OUT/$d" && sha256sum --quiet -c "$(sums $d)" ) \
            || { echo "$d: files are missing or checksums do not match: run $0" >&2; exit 1; }
        echo "done: $OUT/$d"
    done
    exit 0
fi

SRC=${1:-$PROJ/dump/appfs}
for d in driver wifi; do
    [ -d "$SRC/$d" ] || { echo "no directory $SRC/$d (how to get it: see the header of this script)" >&2; exit 1; }
    # Check before copying: a foreign module must not get onto the card.
    ( cd "$SRC/$d" && sha256sum --quiet -c "$(sums $d)" )
done
for d in driver wifi; do
    mkdir -p "$OUT/$d"
    while read -r _sum f; do
        cp "$SRC/$d/$f" "$OUT/$d/$f"
    done < "$(sums $d)"
    echo "done: $OUT/$d"
done
