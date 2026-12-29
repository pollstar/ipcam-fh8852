#!/bin/sh
# Static busybox and dropbear for this camera — ROADMAP stage 3.1.
#
#   custom/tools/build_static.sh            build in the openipc-build:24.04 container
#   custom/tools/build_static.sh --inner    the same without a container (called inside it)
#
# Why: the stock busybox is cut down (it lacks half the applets that start.sh needs),
# and instead of the vendor `telnetd -p 2360` with a password in clear text SSH is needed (stage 4.4).
#
# THE TOOLCHAIN IS NOT THE APPLICATION'S ONE. Here the hard-float musl from V851SE is taken:
#   ../openipc_v851se/firmware/output/host/bin/arm-openipc-linux-musleabihf-
# The application (custom/tools/build.sh) is built with the soft-float FH8852 toolchain because
# it links with stock .so files and SDK libraries. These utilities are static and link with no
# vendor library, so the application ABI does not concern them, and hard-float
# on ARMv7 with NEON is simply faster. The FH8852V201 processor is ARMv7 with VFPv4/NEON (doc/stock-firmware.md →
# "Toolchains and ABI"), hard-float code runs on it normally: the ABI matters only at the
# call boundary between objects, and there is none here — everything inside the binary is its own.
#
# Sources are taken from the dl cache of an already built OpenIPC V851SE (nothing to download):
#   ../openipc_v851se/firmware/output/buildroot-*/dl/busybox/busybox-1.36.1.tar.bz2
#   ../openipc_v851se/firmware/output/buildroot-*/dl/dropbear-openipc/dropbear-2022.82.tar.bz2
# The busybox config is OpenIPC's (general/package/busybox/busybox.config) plus the applets below.
#
# mdnsd is built separately: custom/tools/build_mdnsd.sh.
# Result: custom/app/out/sd/custom/bin/{busybox,dropbear} (dropbear multi: dropbear, dropbearkey, scp).
#
# About statx: musl 1.2.x on 32-bit platforms calls statx (ARM syscall 397) and falls back
# to fstatat64 only on ENOSYS. On V851SE the vendor took 397/398 for pidfd_*, the fallback did not
# trigger, and musl_nostatx.c exists there for that.
#
# HERE IT IS NOT NEEDED — VERIFIED ON A LIVE CAMERA (2026-12-20). Kernel 4.9.129 (Fullhan,
# #2 PREEMPT of 16.01.2026, gcc 6.5.0 uclibc): statx appeared in 4.11, pidfd_open in 5.3,
# and the vendor has not taken their numbers for anything. Verified with two static binaries built
# with this same toolchain and these same flags:
#   - syscall(397, ...) returned -1 with errno 38 (ENOSYS) — the call really does not exist,
#     that is, the musl fallback to fstatat64 works normally;
#   - stat("/tmp") from musl worked correctly (mode=41777), without "Invalid argument".
# This also confirmed the main assumption of this script: a static hard-float binary
# starts and works on a stock camera (uClibc rootfs, soft-float).
# This question could not be settled from the dump: kallsyms is off in the kernel (there are no symbol
# name tables in the image at all — `sys_openat` and `do_mmap` are not found there either), so the absence
# of the strings "statx"/"pidfd" proved nothing.
#
# If on another kernel revision stat does start failing with "Invalid argument" — hook up
# musl_nostatx.c from V851SE: uncomment the NOSTATX block below, the object will go by itself
# into EXTRA_LDFLAGS (busybox) and LDFLAGS (dropbear).
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
APP=$PROJ/custom/app
IMAGE=${IMAGE:-openipc-build:24.04}
# V851SE toolchain and dl cache. Overridable: V851=<path to openipc_v851se>.
V851=${V851:-$(cd "$PROJ/../openipc_v851se" 2>/dev/null && pwd || echo "")}

if [ "${1:-}" != "--inner" ]; then
    [ -n "$V851" ] || { echo "не найден openipc_v851se (тулчейн и исходники): задайте V851=<путь>" >&2; exit 1; }
    [ -x "$V851/firmware/output/host/bin/arm-openipc-linux-musleabihf-gcc" ] \
        || { echo "нет тулчейна $V851/firmware/output/host/bin/arm-openipc-linux-musleabihf-gcc: сначала соберите OpenIPC V851SE" >&2; exit 1; }
    docker image inspect "$IMAGE" > /dev/null 2>&1 \
        || { echo "нет образа $IMAGE: соберите его через $V851/firmware/build.sh" >&2; exit 1; }
    # $HOME is mounted at the same path and as the same user — as in build.sh:
    # the paths are absolute, otherwise gcc and make would disagree on directory names.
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

# stat() without statx — not needed so far (see header). If stat starts failing on the camera:
# NOSTATX=$BUILD/musl_nostatx.o
# $CROSS-gcc -Os -Wall -c "$V851/app/tools/musl_nostatx.c" -o "$NOSTATX"
NOSTATX=

# ---------- busybox ----------
tar -xjf "$BB_TAR" -C "$BUILD"
BB=$BUILD/busybox-1.36.1
cp "$FW/general/package/busybox/busybox.config" "$BB/.config"

# Enable an option (or change a value) in the busybox .config.
setcfg() {
    sed -i -e "/^CONFIG_$1=/d" -e "/^# CONFIG_$1 is not set/d" "$BB/.config"
    echo "CONFIG_$1=$2" >> "$BB/.config"
}
setcfg STATIC y
setcfg CROSS_COMPILER_PREFIX "\"$CROSS-\""
setcfg PREFIX "\"./_install\""
# -Wl,: kbuild strips such flags from the intermediate ld -r, the object gets only into the final link
[ -n "$NOSTATX" ] && setcfg EXTRA_LDFLAGS "\"-Wl,$NOSTATX\""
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
    grep -q "^CONFIG_$o=y" "$BB/.config" || { echo "busybox: CONFIG_$o не включилась" >&2; exit 1; }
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
    ./configure --host=$CROSS CC=$CROSS-gcc ${NOSTATX:+LDFLAGS="$NOSTATX"} \
        --enable-static --disable-zlib --enable-bundled-libtom \
        --disable-harden --disable-wtmp --disable-lastlog --disable-utmp --disable-utmpx \
        --disable-pututline --disable-pututxline > /dev/null
    make -j"$JOBS" MULTI=1 STATIC=1 SCPPROGRESS=1 PROGRAMS="dropbear dropbearkey scp"
)
install -m 0755 "$DB/dropbearmulti" "$DEST/dropbear"

$CROSS-strip "$DEST/busybox" "$DEST/dropbear"
for f in "$DEST/busybox" "$DEST/dropbear"; do
    # Static: a dynamic binary will not start on the camera — there is no musl of its own there.
    $CROSS-readelf -l "$f" | grep -q INTERP && { echo "$f: динамический (есть INTERP)" >&2; exit 1; }
    # ARMv7 hard-float: the stock kernel does not reject such, but let it be visible in the build log.
    echo "$f: $(stat -c %s "$f") байт, static, $($CROSS-readelf -A "$f" | awk -F': ' '/Tag_FP_arch|Tag_ABI_VFP_args/{printf "%s ", $2}')"
done

echo "=== готово: $DEST"
ls -l "$DEST"
