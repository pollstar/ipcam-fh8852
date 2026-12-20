#!/bin/sh
# Статические busybox и dropbear для этой камеры — ROADMAP этап 3.1.
#
#   custom/tools/build_static.sh            сборка в контейнере openipc-build:24.04
#   custom/tools/build_static.sh --inner    то же без контейнера (вызывается внутри него)
#
# Зачем: стоковый busybox урезан (в нём нет половины applet'ов, которые нужны start.sh),
# а вместо вендорского `telnetd -p 2360` с паролем открытым текстом нужен SSH (этап 4.4).
#
# ТУЛЧЕЙН — НЕ ТОТ, ЧТО У ПРИЛОЖЕНИЯ. Здесь берётся hard-float musl от V851SE:
#   ../openipc_v851se/firmware/output/host/bin/arm-openipc-linux-musleabihf-
# Приложение (custom/tools/build.sh) собирается soft-float тулчейном FH8852, потому что
# линкуется со стоковыми .so и библиотеками SDK. Эти утилиты статические и ни с одной
# вендорской библиотекой не линкуются, поэтому ABI приложения их не касается, а hard-float
# на ARMv7 с NEON просто быстрее. Процессор FH8852V201 — ARMv7 с VFPv4/NEON (README →
# «Чем работать дальше»), hard-float код на нём исполняется штатно: ABI важен только на
# границе вызовов между объектами, а её здесь нет — внутри бинарника всё своё.
#
# Исходники берутся из dl-кэша уже собранного OpenIPC V851SE (качать ничего не надо):
#   ../openipc_v851se/firmware/output/buildroot-*/dl/busybox/busybox-1.36.1.tar.bz2
#   ../openipc_v851se/firmware/output/buildroot-*/dl/dropbear-openipc/dropbear-2022.82.tar.bz2
# Конфиг busybox — OpenIPC (general/package/busybox/busybox.config) плюс applet'ы ниже.
#
# mdnsd здесь НЕ собирается: mDNS — этап 3.3, после того как заработает сеть.
# Результат: custom/app/out/sd/custom/bin/{busybox,dropbear} (dropbear multi: dropbear, dropbearkey, scp).
#
# О statx: musl 1.2.x на 32-битных платформах зовёт statx (ARM syscall 397) и откатывается
# на fstatat64 только по ENOSYS. У V851SE вендор занял 397/398 под pidfd_*, откат не
# срабатывал, и там для этого есть musl_nostatx.c.
#
# ЗДЕСЬ ЭТО НЕ НУЖНО — ПРОВЕРЕНО НА ЖИВОЙ КАМЕРЕ (2026-12-20). Ядро 4.9.129 (Fullhan,
# #2 PREEMPT от 16.01.2026, gcc 6.5.0 uclibc): statx появился в 4.11, pidfd_open в 5.3,
# и вендор их номера ничем не занял. Проверено двумя статическими бинарниками, собранными
# этим же тулчейном и этими же флагами:
#   - syscall(397, ...) вернул -1 с errno 38 (ENOSYS) — вызова действительно нет,
#     то есть откат musl на fstatat64 отрабатывает штатно;
#   - stat("/tmp") из musl отработал верно (mode=41777), без "Invalid argument".
# Заодно подтвердилось главное допущение этого скрипта: статический hard-float бинарник
# на стоковой камере (rootfs uClibc, soft-float) запускается и работает.
# По дампу этот вопрос не решался: в ядре выключен kallsyms (таблицы имён символов в образе
# нет вообще — `sys_openat` и `do_mmap` там тоже не находятся), так что отсутствие строк
# "statx"/"pidfd" ничего не доказывало.
#
# Если на другой ревизии ядра stat всё же начнёт падать с "Invalid argument" — подключить
# musl_nostatx.c от V851SE: раскомментировать блок NOSTATX ниже, объект сам уедет
# в EXTRA_LDFLAGS (busybox) и LDFLAGS (dropbear).
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-openipc-build:24.04}
# Тулчейн и dl-кэш V851SE. Переопределяется: V851=<путь к openipc_v851se>.
V851=${V851:-$(cd "$PROJ/../openipc_v851se" 2>/dev/null && pwd || echo "")}

if [ "${1:-}" != "--inner" ]; then
    [ -n "$V851" ] || { echo "не найден openipc_v851se (тулчейн и исходники): задайте V851=<путь>" >&2; exit 1; }
    [ -x "$V851/firmware/output/host/bin/arm-openipc-linux-musleabihf-gcc" ] \
        || { echo "нет тулчейна $V851/firmware/output/host/bin/arm-openipc-linux-musleabihf-gcc: сначала соберите OpenIPC V851SE" >&2; exit 1; }
    docker image inspect "$IMAGE" > /dev/null 2>&1 \
        || { echo "нет образа $IMAGE: соберите его через $V851/firmware/build.sh" >&2; exit 1; }
    # $HOME монтируется по тому же пути и от того же пользователя — как в build.sh:
    # пути абсолютные, иначе gcc и make разойдутся в именах каталогов.
    exec docker run --rm --network host \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_static.sh" --inner
fi

CROSS=arm-openipc-linux-musleabihf
FW=$V851/firmware
export PATH="$FW/output/host/bin:$PATH"
command -v $CROSS-gcc > /dev/null || { echo "нет тулчейна $CROSS-gcc в PATH" >&2; exit 1; }

DL=$(ls -d "$FW"/output/buildroot-*/dl | head -n1)
BB_TAR=$DL/busybox/busybox-1.36.1.tar.bz2
DB_TAR=$DL/dropbear-openipc/dropbear-2022.82.tar.bz2
for f in "$BB_TAR" "$DB_TAR"; do
    [ -f "$f" ] || { echo "нет исходников $f: соберите OpenIPC V851SE (там они скачиваются)" >&2; exit 1; }
done
JOBS=$(nproc)

BUILD=$APP/out/build/static
DEST=$APP/out/sd/custom/bin
rm -rf "$BUILD"
mkdir -p "$BUILD" "$DEST"

# stat() без statx — пока не нужен (см. шапку). Если на камере stat начнёт падать:
# NOSTATX=$BUILD/musl_nostatx.o
# $CROSS-gcc -Os -Wall -c "$V851/app/tools/musl_nostatx.c" -o "$NOSTATX"
NOSTATX=

# ---------- busybox ----------
tar -xjf "$BB_TAR" -C "$BUILD"
BB=$BUILD/busybox-1.36.1
cp "$FW/general/package/busybox/busybox.config" "$BB/.config"

# Включить опцию (или поменять значение) в .config busybox.
setcfg() {
    sed -i -e "/^CONFIG_$1=/d" -e "/^# CONFIG_$1 is not set/d" "$BB/.config"
    echo "CONFIG_$1=$2" >> "$BB/.config"
}
setcfg STATIC y
setcfg CROSS_COMPILER_PREFIX "\"$CROSS-\""
setcfg PREFIX "\"./_install\""
# -Wl,: kbuild убирает такие флаги из промежуточного ld -r, объект попадает только в финальную линковку
[ -n "$NOSTATX" ] && setcfg EXTRA_LDFLAGS "\"-Wl,$NOSTATX\""
# Чего нет в урезанном стоковом busybox и в конфиге OpenIPC (остальное — httpd/nc/wget/ip/
# udhcpc/devmem/watchdog/mkpasswd/start-stop-daemon/ntpd — в конфиге OpenIPC уже есть).
# telnetd: start.sh поднимает его только по файлу-флагу etc/telnet, для отладки.
setcfg TELNETD y
setcfg FEATURE_TELNETD_STANDALONE y
setcfg FEATURE_TELNETD_INETD_WAIT y
setcfg CRYPTPW y
# fsck.fat стокового образа нет, а раздел записей на карте надо чинить (start.local.sh,
# local_late): у busybox есть только fsck как обёртка, поэтому раздел монтируется без
# проверки — см. комментарий в start.local.sh.
# Applet'ы ссылками в /tmp/bin: при --install -s нужен абсолютный путь к busybox,
# он берётся из /proc/self/exe.
setcfg FEATURE_INSTALLER y
yes "" | make -C "$BB" oldconfig > /dev/null
for o in STATIC TELNETD CRYPTPW HTTPD NC WGET IP UDHCPC DEVMEM WATCHDOG MKPASSWD; do
    grep -q "^CONFIG_$o=y" "$BB/.config" || { echo "busybox: CONFIG_$o не включилась" >&2; exit 1; }
done
make -C "$BB" -j"$JOBS" busybox
install -m 0755 "$BB/busybox" "$DEST/busybox"

# ---------- dropbear ----------
tar -xjf "$DB_TAR" -C "$BUILD"
DB=$BUILD/dropbear-2022.82
# localoptions.h: как у OpenIPC (dropbear-openipc.mk), но под нашу схему:
#  - пароль проверяется через crypt() из musl по /etc/shadow (bind-mount копии из /tmp/etc);
#  - PATH сессии (DEFAULT_PATH, для uid 0 — DEFAULT_ROOT_PATH) начинается с /tmp/bin:
#    там ссылки на свой busybox и scp;
#  - ключи хоста задаются явно ключом -r из start.sh, стоковый /etc/dropbear read-only.
cat > "$DB/localoptions.h" <<'EOF'
#define DROPBEAR_DSS 0
#define DO_HOST_LOOKUP 0
#define DROPBEAR_X11FWD 0
#define DROPBEAR_SVR_PASSWORD_AUTH 1
#define DEFAULT_PATH "/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin"
#define DEFAULT_ROOT_PATH "/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin"
#define DROPBEAR_PIDFILE "/tmp/dropbear.pid"
EOF
(
    cd "$DB"
    ./configure --host=$CROSS CC=$CROSS-gcc ${NOSTATX:+LDFLAGS="$NOSTATX"} \
        --enable-static --disable-zlib --enable-bundled-libtom \
        --disable-harden --disable-wtmp --disable-lastlog --disable-utmp --disable-utmpx \
        --disable-pututline --disable-pututxline > /dev/null
    make -j"$JOBS" MULTI=1 STATIC=1 SCPPROGRESS=1 PROGRAMS="dropbear dropbearkey scp"
)
install -m 0755 "$DB/dropbearmulti" "$DEST/dropbear"

$CROSS-strip "$DEST/busybox" "$DEST/dropbear"
for f in "$DEST/busybox" "$DEST/dropbear"; do
    # Статический: динамический бинарник на камере не запустится — своей musl там нет.
    $CROSS-readelf -l "$f" | grep -q INTERP && { echo "$f: динамический (есть INTERP)" >&2; exit 1; }
    # ARMv7 hard-float: стоковое ядро таких не отвергает, но пусть будет видно в логе сборки.
    echo "$f: $(stat -c %s "$f") байт, static, $($CROSS-readelf -A "$f" | awk -F': ' '/Tag_FP_arch|Tag_ABI_VFP_args/{printf "%s ", $2}')"
done

echo "=== готово: $DEST"
ls -l "$DEST"
