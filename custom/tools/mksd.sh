#!/bin/sh
# Разметка SD-карты под эту камеру — ROADMAP этап 3.2: два раздела FAT32.
#
#   sudo custom/tools/mksd.sh /dev/sdX
#
#   p1  CAMSYS  1 ГиБ   система: custom/ (скрипты, bin, www), логи
#   p2  CAMREC  остаток записи: видео и фото
#
# Зачем два раздела, а не один (как было до этого):
#  - запись видео идёт постоянно и рвёт ФС при отключении питания; чинить (fsck) 116 ГБ
#    долго, а 1 ГиБ системного раздела — быстро. Разделив, мы не рискуем своим хозяйством
#    из-за испорченной записи;
#  - приложение начинает писать только после появления /tmp/rec.ready, где лежит путь, —
#    значит систему можно поднять и смонтировать раздел записей потом, в фоне.
# Так же сделано у openipc_v851se (app/tools/mksd.sh), оттуда же взяты и грабли ниже.
#
# ВАЖНО: ext4/exfat в стоковом ядре этой камеры нет — только vfat (проверено по образу
# ядра: в списке ФС есть vfat, ext4 отсутствует). Поэтому оба раздела FAT32.
#
# Начало p2 задаётся ЯВНО. Без start= sfdisk (2.34) кладёт p2 в первую свободную дыру
# (1 МиБ) и тянет до конца карты — p2 перекрывает p1, и запись видео затирает систему.
# У V851SE так и случилось 2026-11-16. Поэтому после разметки стоит проверка на перекрытие.
#
# Что делает:
#  1. бэкап: если на p1 есть FAT, копирует его целиком в custom/app/out/sd_backup/<дата>;
#  2. стирает карту, размечает, форматирует;
#  3. раскладывает на p1 своё дерево тем же кодом, что и заливка (deploy.sh --local).
# Работает только со съёмным диском (RM=1) до 512 ГБ и спрашивает подтверждение.
set -eu

DEV=${1:-}
[ -n "$DEV" ] || { sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 1; }
[ "$(id -u)" = 0 ] || { echo "запускать через sudo" >&2; exit 1; }
[ -b "$DEV" ] || { echo "$DEV — не блочное устройство" >&2; exit 1; }
[ "$(lsblk -dno TYPE "$DEV")" = disk ] || { echo "$DEV — не диск целиком (нужен /dev/sdX, не /dev/sdX1)" >&2; exit 1; }
[ "$(lsblk -dno RM "$DEV" | tr -d ' ')" = 1 ] || { echo "$DEV не съёмный (RM=0), отказываюсь" >&2; exit 1; }
SIZE=$(lsblk -dbno SIZE "$DEV")
[ "$SIZE" -le $((512 * 1000 * 1000 * 1000)) ] || { echo "$DEV больше 512 ГБ, отказываюсь" >&2; exit 1; }
for p in $(lsblk -lno MOUNTPOINT "$DEV"); do
    case "$p" in /|/boot|/home*|/usr*|/var*) echo "на $DEV смонтирован $p, отказываюсь" >&2; exit 1 ;; esac
done

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
OWNER=${SUDO_UID:-0}:${SUDO_GID:-0}
P1=${DEV}1 P2=${DEV}2
case "$DEV" in *[0-9]) P1=${DEV}p1 P2=${DEV}p2 ;; esac      # mmcblk0 → mmcblk0p1

lsblk -o NAME,SIZE,MODEL,TRAN,RM,FSTYPE,LABEL,MOUNTPOINT "$DEV"
printf '\nВСЁ на %s будет стёрто (бэкап p1 — в custom/app/out/sd_backup/). Набери yes: ' "$DEV"
read -r ans
[ "$ans" = yes ] || { echo "отменено"; exit 1; }

MNT=$(mktemp -d)
trap 'umount "$MNT" 2>/dev/null || true; rmdir "$MNT" 2>/dev/null || true' EXIT
for p in $(lsblk -lnpo NAME "$DEV" | tail -n +2); do umount "$p" 2>/dev/null || true; done

# ---------- 1. бэкап ----------
# На карте этой камеры лежал full.bin — дамп флеша, единственный путь отката прошивки.
# Копия есть в dump/, но бэкапим всё равно: карта могла нести и что-то ещё.
BK=
if [ -n "${RESTORE:-}" ]; then
    BK=$(cd "$RESTORE" && pwd)
    echo "бэкап не снимаем, берём $BK"
elif [ -b "$P1" ] && [ "$(lsblk -no FSTYPE "$P1")" = vfat ]; then
    BK=$PROJ/custom/app/out/sd_backup/$(date +%Y%m%d_%H%M%S)
    mkdir -p "$BK"
    mount -o ro "$P1" "$MNT"
    cp -a "$MNT"/. "$BK"/
    umount "$MNT"
    chown -R "$OWNER" "$PROJ/custom/app/out/sd_backup"
    echo "бэкап p1: $BK ($(du -sh "$BK" | cut -f1))"
else
    echo "FAT-раздела 1 нет, бэкап пропущен"
fi

# ---------- 2. разметка ----------
for p in $(lsblk -lnpo NAME "$DEV" | tail -n +2); do wipefs -aq "$p" || true; done
wipefs -aq "$DEV"
# start= у обоих разделов — обязательно, см. шапку (иначе p2 перекроет p1).
# 32 МиБ в начале не трогаем: у стокового U-Boot этой платы там ничего нет, но так же
# сделано у V851SE, и терять 32 МиБ из 116 ГБ незачем ради единообразия.
printf 'label: dos\nstart=32MiB, size=1GiB, type=c\nstart=1088MiB, type=c\n' | sfdisk -q "$DEV"
udevadm settle
sleep 1
[ -b "$P1" ] && [ -b "$P2" ] || { echo "после разметки нет $P1/$P2" >&2; exit 1; }
s1=$(cat "/sys/class/block/$(basename "$P1")/start") n1=$(cat "/sys/class/block/$(basename "$P1")/size")
s2=$(cat "/sys/class/block/$(basename "$P2")/start")
[ "$s2" -ge $((s1 + n1)) ] || { echo "p2 (с сектора $s2) перекрывает p1 ($s1 + $n1), стоп" >&2; exit 1; }
mkfs.vfat -F 32 -n CAMSYS "$P1" > /dev/null
mkfs.vfat -F 32 -s 64 -n CAMREC "$P2" > /dev/null      # кластер 32 КиБ: крупные файлы видео
echo "размечено:"; lsblk -o NAME,SIZE,FSTYPE,LABEL "$DEV"

# ---------- 3. система на p1 ----------
# Раскладку собирает deploy.sh --local — один и тот же код, что и при обычной заливке,
# чтобы дерево на карте не разъезжалось с тем, что льётся потом.
mount -o uid="${SUDO_UID:-0}",gid="${SUDO_GID:-0}" "$P1" "$MNT"
if [ -n "$BK" ]; then
    # full.bin с прошлой карты не возвращаем: он занимает 8 МБ, а копия есть в dump/.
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
echo "на p1:"; ls -la "$MNT" "$MNT/custom"
umount "$MNT"
echo
echo "готово. Дальше: вынуть карту, вставить в камеру, перезагрузить."
echo "Раздел записей ($P2, CAMREC) камера смонтирует сама — local_late в start.local.sh."
