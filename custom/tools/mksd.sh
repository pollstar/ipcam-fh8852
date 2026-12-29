#!/bin/sh
# Partitioning the SD card for this camera — ROADMAP stage 3.2: two FAT32 partitions.
#
#   sudo custom/tools/mksd.sh /dev/sdX
#
#   p1  CAMSYS  1 GiB   system: custom/ (scripts, bin, www), logs
#   p2  CAMREC  the rest for recording: video and photos
#
# Why two partitions and not one (as before):
#  - video recording goes on constantly and tears the filesystem on power-off; repairing (fsck) 116 GB
#    takes long, while the 1 GiB system partition is quick. By separating them we do not put our own files at risk
#    because of a corrupted recording;
#  - the application starts recording only after /tmp/rec.ready appears, which holds the path, —
#    so the system can be brought up and the recordings partition mounted later, in the background.
# openipc_v851se does the same (app/tools/mksd.sh), and the pitfalls below are taken from there.
#
# IMPORTANT: the stock kernel of this camera has no ext4/exfat — only vfat (checked against the kernel
# image: the filesystem list has vfat, ext4 is absent). So both partitions are FAT32.
#
# The start of p2 is set EXPLICITLY. Without start= sfdisk (2.34) puts p2 into the first free hole
# (1 MiB) and stretches it to the end of the card — p2 overlaps p1, and video recording overwrites the system.
# That is what happened on V851SE on 2026-11-16. So there is an overlap check after partitioning.
#
# What it does:
#  1. backup: if p1 has a FAT, copies all of it into custom/app/out/sd_backup/<date>;
#  2. wipes the card, partitions, formats;
#  3. lays out our tree on p1 with the same code as the upload (deploy.sh --local).
# Works only with a removable disk (RM=1) up to 512 GB and asks for confirmation.
set -eu

DEV=${1:-}
[ -n "$DEV" ] || { sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 1; }
[ "$(id -u)" = 0 ] || { echo "run with sudo" >&2; exit 1; }
[ -b "$DEV" ] || { echo "$DEV is not a block device" >&2; exit 1; }
[ "$(lsblk -dno TYPE "$DEV")" = disk ] || { echo "$DEV is not a whole disk (use /dev/sdX, not /dev/sdX1)" >&2; exit 1; }
[ "$(lsblk -dno RM "$DEV" | tr -d ' ')" = 1 ] || { echo "$DEV is not removable (RM=0), refusing" >&2; exit 1; }
SIZE=$(lsblk -dbno SIZE "$DEV")
[ "$SIZE" -le $((512 * 1000 * 1000 * 1000)) ] || { echo "$DEV is larger than 512 GB, refusing" >&2; exit 1; }
for p in $(lsblk -lno MOUNTPOINT "$DEV"); do
    case "$p" in /|/boot|/home*|/usr*|/var*) echo "$DEV is mounted on $p, refusing" >&2; exit 1 ;; esac
done

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
OWNER=${SUDO_UID:-0}:${SUDO_GID:-0}
P1=${DEV}1 P2=${DEV}2
case "$DEV" in *[0-9]) P1=${DEV}p1 P2=${DEV}p2 ;; esac      # mmcblk0 → mmcblk0p1

lsblk -o NAME,SIZE,MODEL,TRAN,RM,FSTYPE,LABEL,MOUNTPOINT "$DEV"
printf '\nEVERYTHING on %s will be erased (p1 backup goes to custom/app/out/sd_backup/). Type yes: ' "$DEV"
read -r ans
[ "$ans" = yes ] || { echo "cancelled"; exit 1; }

MNT=$(mktemp -d)
trap 'umount "$MNT" 2>/dev/null || true; rmdir "$MNT" 2>/dev/null || true' EXIT
for p in $(lsblk -lnpo NAME "$DEV" | tail -n +2); do umount "$p" 2>/dev/null || true; done

# ---------- 1. backup ----------
# The card of this camera held full.bin — a flash dump, the only firmware rollback path.
# There is a copy in dump/, but we back up anyway: the card could have carried something else too.
BK=
if [ -n "${RESTORE:-}" ]; then
    BK=$(cd "$RESTORE" && pwd)
    echo "not making a backup, using $BK"
elif [ -b "$P1" ] && [ "$(lsblk -no FSTYPE "$P1")" = vfat ]; then
    BK=$PROJ/custom/app/out/sd_backup/$(date +%Y%m%d_%H%M%S)
    mkdir -p "$BK"
    mount -o ro "$P1" "$MNT"
    cp -a "$MNT"/. "$BK"/
    umount "$MNT"
    chown -R "$OWNER" "$PROJ/custom/app/out/sd_backup"
    echo "p1 backup: $BK ($(du -sh "$BK" | cut -f1))"
else
    echo "no FAT partition 1, backup skipped"
fi

# ---------- 2. partitioning ----------
for p in $(lsblk -lnpo NAME "$DEV" | tail -n +2); do wipefs -aq "$p" || true; done
wipefs -aq "$DEV"
# start= for both partitions is mandatory, see header (otherwise p2 will overlap p1).
# We do not touch the 32 MiB at the beginning: the stock U-Boot of this board has nothing there, but it is done
# the same way on V851SE, and there is no reason to lose uniformity over 32 MiB out of 116 GB.
printf 'label: dos\nstart=32MiB, size=1GiB, type=c\nstart=1088MiB, type=c\n' | sfdisk -q "$DEV"
udevadm settle
sleep 1
[ -b "$P1" ] && [ -b "$P2" ] || { echo "no $P1/$P2 after partitioning" >&2; exit 1; }
s1=$(cat "/sys/class/block/$(basename "$P1")/start") n1=$(cat "/sys/class/block/$(basename "$P1")/size")
s2=$(cat "/sys/class/block/$(basename "$P2")/start")
[ "$s2" -ge $((s1 + n1)) ] || { echo "p2 (from sector $s2) overlaps p1 ($s1 + $n1), stopping" >&2; exit 1; }
mkfs.vfat -F 32 -n CAMSYS "$P1" > /dev/null
mkfs.vfat -F 32 -s 64 -n CAMREC "$P2" > /dev/null      # 32 KiB cluster: large video files
echo "partitioned:"; lsblk -o NAME,SIZE,FSTYPE,LABEL "$DEV"

# ---------- 3. system on p1 ----------
# The layout is assembled by deploy.sh --local — the same code as for a normal upload,
# so that the tree on the card does not diverge from what is uploaded later.
mount -o uid="${SUDO_UID:-0}",gid="${SUDO_GID:-0}" "$P1" "$MNT"
if [ -n "$BK" ]; then
    # We do not put back full.bin from the previous card: it takes 8 MB, and there is a copy in dump/.
    [ -d "$BK/custom" ] && cp -r "$BK/custom" "$MNT/"
fi
su_user=${SUDO_USER:-}
if [ -n "$su_user" ]; then
    su "$su_user" -c "sh '$PROJ/custom/tools/deploy.sh' --local '$MNT/custom'"
else
    sh "$PROJ/custom/tools/deploy.sh" --local "$MNT/custom"
fi
chown -R "$OWNER" "$MNT" 2>/dev/null || true
sync
echo "on p1:"; ls -la "$MNT" "$MNT/custom"
umount "$MNT"
echo
echo "done. Next: remove the card, insert it into the camera, reboot."
echo "The camera mounts the recordings partition ($P2, CAMREC) itself: local_late in start.local.sh."
