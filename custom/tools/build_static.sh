#!/bin/sh
# Static busybox and dropbear for this camera — ROADMAP stage 3.1.
#
#   custom/tools/build_static.sh            build in the ipcam-build:24.04 container
#   custom/tools/build_static.sh --inner    the same without a container (called inside it)
#
# Why: the stock busybox is cut down (it lacks half the applets that start.sh needs),
# and instead of the vendor `telnetd -p 2360` with a password in clear text SSH is needed (stage 4.4).
#
# The toolchain is the application's one (custom/tools/get_toolchain.sh, soft-float musl). The utilities are static:
# they link neither with the stock .so files (uClibc) nor with the SDK libraries.
#
# The source archives are in dl/, custom/tools/get_sources.sh puts them there (DL=<directory> — take from elsewhere).
# The busybox config is OpenIPC's (custom/tools/busybox.config) plus the applets below.
#
# mdnsd is built separately: custom/tools/build_mdnsd.sh.
# Result: custom/app/out/sd/custom/bin/{busybox,dropbear} (dropbear multi: dropbear, dropbearkey, scp).
#
# musl calls statx first and falls back to fstatat64 on ENOSYS. The stock kernel (4.9.129) has no statx and
# answers ENOSYS, as it should, so no workaround is needed: checked on the camera.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-ipcam-build:24.04}
SDK=$PROJ/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
DL=${DL:-$PROJ/dl}

if [ "${1:-}" != "--inner" ]; then
    sh "$PROJ/custom/tools/get_toolchain.sh" --check
    IMAGE="$IMAGE" sh "$PROJ/custom/tools/docker_image.sh"
    # $HOME is mounted at the same path and as the same user — as in build.sh:
    # the paths are absolute, otherwise gcc and make would disagree on directory names.
    exec docker run --rm --network host \
        --user "$(id -u):$(id -g)" -e HOME="$HOME" -e DL="$DL" \
        -v "$HOME:$HOME" -w "$APP" \
        "$IMAGE" sh "$PROJ/custom/tools/build_static.sh" --inner
fi

CROSS=arm-openipc-linux-musleabi
ARCH="-march=armv7-a -mtune=cortex-a7 -mthumb -mfloat-abi=soft"
export PATH="$SDK/bin:$PATH"
command -v $CROSS-gcc > /dev/null || { echo "no toolchain $CROSS-gcc in PATH" >&2; exit 1; }

BB_TAR=$DL/busybox-1.36.1.tar.bz2
DB_TAR=$DL/dropbear-2022.82.tar.bz2
for f in "$BB_TAR" "$DB_TAR"; do
    [ -f "$f" ] || { echo "no sources $f: run custom/tools/get_sources.sh" >&2; exit 1; }
done
JOBS=$(nproc)

BUILD=$APP/out/build/static
DEST=$APP/out/sd/custom/bin
rm -rf "$BUILD"
mkdir -p "$BUILD" "$DEST"

# ---------- busybox ----------
tar -xjf "$BB_TAR" -C "$BUILD"
BB=$BUILD/busybox-1.36.1
# httpd runs /onvif/<name>_service as CGI: ONVIF clients expect exactly this path (svc/onvif.sh)
for p in "$PROJ"/custom/tools/busybox-patches/*.patch; do
    patch -d "$BB" -p1 --no-backup-if-mismatch < "$p" > /dev/null
done
cp "$PROJ/custom/tools/busybox.config" "$BB/.config"

# Enable an option (or change a value) in the busybox .config.
setcfg() {
    sed -i -e "/^CONFIG_$1=/d" -e "/^# CONFIG_$1 is not set/d" "$BB/.config"
    echo "CONFIG_$1=$2" >> "$BB/.config"
}
setcfg STATIC y
setcfg CROSS_COMPILER_PREFIX "\"$CROSS-\""
setcfg PREFIX "\"./_install\""
setcfg EXTRA_CFLAGS "\"$ARCH\""
# What is missing from the cut-down stock busybox and from the OpenIPC config (the rest — httpd/nc/wget/ip/
# udhcpc/devmem/watchdog/mkpasswd/start-stop-daemon/ntpd — is already in the OpenIPC config).
# telnetd: start.sh brings it up only by the flag file etc/telnet, for debugging.
setcfg TELNETD y
setcfg FEATURE_TELNETD_STANDALONE y
setcfg FEATURE_TELNETD_INETD_WAIT y
setcfg CRYPTPW y
# The stock image has no fsck.fat, and the recordings partition on the card has to be repaired (start.local.sh,
# local_late): busybox has only fsck as a wrapper, so the partition is mounted without a
# check — see the comment in start.local.sh.
# Applets as links in /tmp/bin: --install -s needs the absolute path to busybox,
# it is taken from /proc/self/exe.
setcfg FEATURE_INSTALLER y
yes "" | make -C "$BB" oldconfig > /dev/null
for o in STATIC TELNETD CRYPTPW HTTPD NC WGET IP UDHCPC DEVMEM WATCHDOG MKPASSWD; do
    grep -q "^CONFIG_$o=y" "$BB/.config" || { echo "busybox: CONFIG_$o was not enabled" >&2; exit 1; }
done
make -C "$BB" -j"$JOBS" busybox
install -m 0755 "$BB/busybox" "$DEST/busybox"

# ---------- dropbear ----------
tar -xjf "$DB_TAR" -C "$BUILD"
DB=$BUILD/dropbear-2022.82
# localoptions.h: as in OpenIPC (dropbear-openipc.mk), but for our scheme:
#  - the password is checked via crypt() from musl against /etc/shadow (bind mount of a copy from /tmp/etc);
#  - the session PATH (DEFAULT_PATH, for uid 0 DEFAULT_ROOT_PATH) starts with /tmp/bin:
#    the links to our busybox and scp are there;
#  - host keys are set explicitly with the -r switch from start.sh, the stock /etc/dropbear is read-only.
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
    ./configure --host=$CROSS CC="$CROSS-gcc $ARCH" \
        --enable-static --disable-zlib --enable-bundled-libtom \
        --disable-harden --disable-wtmp --disable-lastlog --disable-utmp --disable-utmpx \
        --disable-pututline --disable-pututxline > /dev/null
    make -j"$JOBS" MULTI=1 STATIC=1 SCPPROGRESS=1 PROGRAMS="dropbear dropbearkey scp"
)
install -m 0755 "$DB/dropbearmulti" "$DEST/dropbear"

$CROSS-strip "$DEST/busybox" "$DEST/dropbear"
for f in "$DEST/busybox" "$DEST/dropbear"; do
    # Static: a dynamic binary will not start on the camera — there is no musl of its own there.
    $CROSS-readelf -l "$f" | grep -q INTERP && { echo "$f: dynamically linked (has INTERP)" >&2; exit 1; }
    # Show the ABI in the build log.
    echo "$f: $(stat -c %s "$f") bytes, static, $($CROSS-readelf -A "$f" | awk -F': ' '/Tag_CPU_arch:/{print $2}')"
done

echo "=== done: $DEST"
ls -l "$DEST"
