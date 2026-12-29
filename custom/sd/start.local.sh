# start.local.sh — platform-specific steps of this camera (ST426-8M, Fullhan FH8852V201).
# Lives next to start.sh on the SD card: <CUSTOM>/start.local.sh. The common start.sh sources
# this file via "." once at the beginning and calls the functions local_early (before the network) and
# local_late (before the application), if they are defined. The contract — ipcam-core/doc/runtime.md.
#
# Everything another camera does not have goes here: kernel modules, media partitions, diagnostics,
# workarounds for vendor quirks. There must be no common code here.
#
# A hook that cares about its return code must end with an explicit return: otherwise the code comes
# from the last command, and log almost always succeeds.

# ---------- kernel modules ----------
# Repeats the stock driver/load_driver.sh, but from the SD card: with the "SD card → own" boot appfs is not
# mounted, /usr/app is empty and nobody loads the modules. The files are put there by custom/tools/get_drivers.sh.
# With a stock boot with the config/init hook the modules are already loaded by this point: those
# we skip, and we do not touch GPIO, so as not to reset the running sensor and Wi-Fi.
# Only builtins, insmod and cat: the function must work on the stock busybox too.
DRV=$CUSTOM/driver

mod_loaded() {
    while read -r _m _rest; do
        [ "$_m" = "$1" ] && return 0
    done < /proc/modules
    return 1
}

# mod_load <module> [parameters] — from the current directory; skips an already loaded one.
mod_load() {
    _mod=$1; shift
    mod_loaded "$_mod" && return 0
    if _err=$(insmod "$_mod.ko" "$@" 2>&1); then
        _loaded="$_loaded $_mod"
        return 0
    fi
    log "insmod $_mod.ko FAILED: $_err"
    return 1
}

# On the Fullhan kernel the directories are called GPIO13, not gpio13.
set_gpio() {
    if [ ! -d /sys/class/gpio/GPIO$1 ]; then
        echo $1 > /sys/class/gpio/export
        echo out > /sys/class/gpio/GPIO$1/direction
    fi
    echo $2 > /sys/class/gpio/GPIO$1/value
}

load_drivers() {
    if [ ! -f $DRV/vmm.ko ]; then
        log "drivers: no $DRV/vmm.ko, modules not loaded (custom/tools/get_drivers.sh, then deploy.sh)"
        return 1
    fi
    _loaded= _rc=0 _pwd=$PWD
    # xbus_rpc opens the ARC firmware by the name from fn= relative to the current directory.
    cd $DRV || return 1

    # The first three are the base: without any of them the rest will not load, we go no further.
    # The mmz address is the mem=38400K boundary from bootargs: recalculate when changing mem=.
    mod_load vmm mmz=anonymous,0,0xA2580000,26624K anony=1 || { cd "$_pwd"; return 1; }
    if ! mod_loaded xbus_rpc; then
        # Sensor and Wi-Fi are held in reset while ARC comes up. Wi-Fi has the opposite polarity.
        set_gpio 13 0
        set_gpio 47 1
        mod_load xbus_rpc fn=rtthread_arc.bin fa=0xbff80000 || _rc=1
        set_gpio 13 1
        set_gpio 47 0
        [ $_rc = 0 ] || { cd "$_pwd"; return 1; }
    fi
    mod_load media_process || { cd "$_pwd"; return 1; }

    # bgm is a hardware background model for motion detection (board.mk: FEAT_MOTION=1). Stock does not
    # load it. Depends only on media_process; put last so as not to change the stock order.
    for _name in isp enc jpeg nna motor bgm; do
        mod_load $_name || _rc=1
    done
    # Wi-Fi+BLE: chip firmware and the whole stack are inside the module, wifi_bt_comb=1 as on stock. Last: without it
    # video and cable work.
    if cd $CUSTOM/wifi 2>/dev/null; then
        mod_load atbm603x_comb_wifi wifi_bt_comb=1 || _rc=1
    else
        log "drivers: no $CUSTOM/wifi, Wi-Fi is off (custom/tools/get_drivers.sh, then deploy.sh)"
    fi
    cd "$_pwd"
    log "drivers: loaded${_loaded:- nothing, all were loaded already}"
    return $_rc
}

# ---------- entropy ----------
# The stock kernel has no hardware RNG and there are few interrupts: by itself it gathers entropy by about the 118th
# second (dmesg: "crng init done"), and until then getrandom() blocks — dropbear accepts
# the connection but does not send the banner. So we keep a seed from the previous run on the SD card: seedrng
# (an applet of our busybox) hands it to the kernel with entropy credit and immediately writes a new one in its place,
# so one seed is never used twice.
# Only seed.credit is credited — written when the generator was already ready. On a new card
# there is none: the first boot waits as before, and the background loop writes a seed for the next one.
# The file is secret, like the host key next to it: do not copy into git or to another camera.
SEED_DIR=$CUSTOM/etc/seedrng

seed_random() {
    [ -n "$BB" ] || return 0            # the stock busybox has no seedrng
    mkdir -p $SEED_DIR
    _err=$($BB seedrng -d $SEED_DIR 2>&1) || log "seedrng: $_err"
    if [ -f $SEED_DIR/seed.credit ]; then
        log "random: generator ready, seed for the next boot saved"
        return 0
    fi
    log "random: no saved seed, SSH will answer in ~2 minutes; from the next boot, at once"
    (
        _i=0
        while [ $_i -lt 60 ] && [ ! -f $SEED_DIR/seed.credit ]; do
            sleep 10
            $BB seedrng -d $SEED_DIR
            _i=$((_i+1))
        done
    ) < /dev/null > /dev/null 2>&1 &
    return 0
}

# ---------- watchdog ----------
# bin/wdog (src/plat/wdog.c) arms /dev/watchdog: a hung camera resets itself after ~35 s. It also reboots it
# if the application must be running (/tmp/app.want, set by run.sh) and there are no frames for 5 minutes.
# Not to arm it — the etc/wdog.off file. Disarm on the fly — kill -INT; with -9 the camera will reset.
start_wdog() {
    [ -x $CUSTOM/bin/wdog ] || { log "wdog: no $CUSTOM/bin/wdog, a hung camera will not reboot by itself"; return 0; }
    [ -f $CUSTOM/etc/wdog.off ] && { log "wdog: disabled (etc/wdog.off)"; return 0; }
    for _p in /proc/[0-9]*/comm; do     # repeated run of start.sh; the stock busybox has no pidof
        read -r _c 2>/dev/null < $_p && [ "$_c" = wdog ] && return 0
    done
    $CUSTOM/bin/wdog -t 16 -a 300 -n 3 -c $CUSTOM/etc/wdog.count \
        -r "PATH=/tmp/bin:\$PATH; sh $CUSTOM/app/run.sh stop; sync; reboot" < /dev/null > /dev/null 2>&1 &
    log "wdog: started, pid $! (check that it is armed: dmesg | grep wdog)"
}

# ---------- before the network ----------
local_early() {
    # Kernel panic — reboot after 5 s instead of hanging until a power cycle. The vendor video drivers crash
    # the kernel if torn down with frames coming. The guard (plat/video_guard.c) protects against the death of vrec,
    # this is insurance for the other cases. We treat an oops as a panic too: after it video cannot be brought up without a reboot anyway.
    echo 5 > /proc/sys/kernel/panic
    echo 1 > /proc/sys/kernel/panic_on_oops

    start_wdog              # before the kernel modules: cover a hang during their loading too

    seed_random

    # debugfs: counters and buffers of the media subsystem (/sys/kernel/debug/...) — will come in handy
    # when debugging the video pipeline (stage 4.3). The stock /bin/mount can do debugfs.
    grep -q " /sys/kernel/debug " /proc/mounts \
        || mount -t debugfs none /sys/kernel/debug 2>/dev/null \
        || log "debugfs mount FAILED"

    load_drivers

    # Kill a process by executable file name. killall may be absent in the stock
    # busybox, so we walk /proc ourselves.
    # It is the process NAME that is compared, not the whole command line: a substring match on cmdline
    # kills any process that merely mentions the name — including the hook itself (the script
    # name gets into its argv) and our telnetd started by start.sh later.
    # Verified on a run: with a substring match the script killed its own shell.
    # We do not touch ourselves or our parent on any match.
    #
    # The name is taken from /proc/N/comm. It is the only reliable source here: local_early
    # runs BEFORE start.sh installs its busybox, that is, in the stock environment,
    # and it has (checked on a live camera) NO readlink, tr, head or killall —
    # /proc/N/exe can be read only via `ls -l`, not readlink. `cat /proc/N/comm` works.
    # Limitation of comm: the name is truncated to 15 characters (TASK_COMM_LEN). Enough for us:
    # "system_wapper" is 13, "telnetd" 7. A name longer than 15 characters must not be passed here.
    kill_by_name() {
        _n=$1 _found=0
        for _p in /proc/[0-9]*; do
            _pid=${_p##*/}
            [ "$_pid" = "$$" ] && continue
            [ "$_pid" = "$PPID" ] && continue
            _cmd=$(cat "$_p/comm" 2>/dev/null)
            if [ "$_cmd" = "$_n" ]; then
                kill "$_pid" 2>/dev/null && _found=$((_found+1))
            fi
        done
        [ "$_found" -gt 0 ] && log "$_n: killed $_found"
        return 0
    }

    # TEMPORARY MEASURE (until stage 4.4): the vendor system_wapper is a root RCE without
    # authentication on UDP 6789, socket on 0.0.0.0 (doc/stock-firmware.md → "system_wapper"). The stock
    # run.sh starts it BEFORE our hook, so we stop it here. This goes away together with the stock
    # run.sh when our own entry point replaces the vendor one entirely.
    kill_by_name system_wapper

    # TEMPORARY MEASURE (until stage 4.4): the vendor telnetd -p 2360 is protected only by the root password
    # and starts before the hook. start.sh brings up our telnetd only by the flag file etc/telnet,
    # and the normal access is dropbear:22. So that two telnetd do not share the port and the vendor one does not
    # stay exposed with a password we do not change, we stop it here.
    # We stop it BEFORE start.sh brings up its telnetd/dropbear (local_early runs earlier),
    # so our own is not affected by this.
    #
    # BUT: it may be stopped only if there is SOMETHING to log in with instead. bin/dropbear alone is not enough —
    # dropbear authenticates by /etc/passwd+/etc/shadow, and our own users are added there by
    # start.sh from etc/passwd.add and etc/shadow.add. Without these files dropbear will come up,
    # but will let in only the stock root, whose password we no longer replace (that replacement
    # was removed from the entry point in 3.2). So the condition is the presence of credentials specifically:
    #   etc/passwd.add (+ shadow.add or authorized_keys) with dropbear built,
    #   or the flag file etc/telnet (our telnetd, debugging).
    # Otherwise we leave the vendor telnetd: it is currently the only way in, and cutting it off
    # without setting up a replacement, means being left without access until appfs is reflashed.
    _have_ssh=0
    [ -x $CUSTOM/bin/dropbear ] && [ -f $CUSTOM/etc/passwd.add ] \
        && { [ -f $CUSTOM/etc/shadow.add ] || [ -f $CUSTOM/etc/authorized_keys ]; } && _have_ssh=1
    if [ "$_have_ssh" = 1 ] || [ -f $CUSTOM/etc/telnet ]; then
        kill_by_name telnetd
    else
        log "no own credentials (etc/passwd.add + shadow.add/authorized_keys) and no etc/telnet: vendor telnetd:2360 is left as the only access"
    fi

    return 0
}

# ---------- before the application ----------
# ---------- camera type detection from the factory config (mtd3) ----------
# WS03T units on the same SoC have DIFFERENT hardware (verified: PTZ travel 2770 versus 8000,
# axis directions, lamp circuit). The factory config (jffs2, mtd3) keeps this in hw.conf and
# is present on any camera. Our environment does not normally mount it (we take our own net.conf
# from the SD card), but for autodetection we mount it ro for a moment and read it.
#
# WHAT WE DO:
#  - all hardware parameters of hw.conf are written to $CUSTOM/hw.detected and to the log as HINTS;
#  - we AUTO-APPLY only what maps one-to-one into our config and is verified:
#    max_ptz_horizontal_step -> ptz_pan_steps, max_ptz_vertical_step -> ptz_tilt_steps.
#    the rest (ptz_*_convert, speeds, lamp_type, ircut) is arranged differently here (own light
#    model, axis direction by the sign of steps) — blind transfer would break behaviour, so
#    we only show it, it is configured deliberately in vrec.conf.
#  - an automatic value is appended to vrec.conf ONLY if the key is not there yet: manual edits and
#    the HTTP API (conf_write keeps foreign keys) have priority forever.
HW_MTD=/dev/mtdblock3
hw_detect() {
    local mnt=/tmp/factory_cfg hw pan tilt

    [ -b $HW_MTD ] || { log "hw: no $HW_MTD, type detection skipped"; return 0; }
    mkdir -p $mnt
    if ! mount -t jffs2 -o ro $HW_MTD $mnt 2>/dev/null; then
        log "hw: cannot mount the factory config ($HW_MTD), type not detected"
        return 0
    fi
    hw=$mnt/hw.conf
    if [ ! -f $hw ]; then
        log "hw: no hw.conf in the factory config, type not detected"
        umount $mnt 2>/dev/null; return 0
    fi

    # Hints: all hardware keys to the card and the log (values as the vendor has them).
    tr -d '\r' < $hw > $CUSTOM/hw.detected
    log "hw: factory hw.conf -> $CUSTOM/hw.detected (hardware hints)"
    for k in max_ptz_horizontal_step max_ptz_vertical_step ptz_horizontal_convert \
             ptz_vertical_convert ptz_horizontal_speed ptz_vertical_speed lamp_type \
             infraredlamp_level whitelamp_level ircut_convert; do
        v=$(sed -n "s/^$k=\([^ #]*\).*/\1/p" $hw | tr -d '\r' | tail -n1)
        [ -n "$v" ] && log "hw:   $k=$v"
    done

    # Auto-application of PTZ travel (the only exact mapping).
    pan=$(sed -n 's/^max_ptz_horizontal_step=\([0-9]*\).*/\1/p' $hw | tail -n1)
    tilt=$(sed -n 's/^max_ptz_vertical_step=\([0-9]*\).*/\1/p' $hw | tail -n1)
    umount $mnt 2>/dev/null

    local vc=$CUSTOM/app/vrec.conf
    [ -f $vc ] || : > $vc
    hw_apply() {    # hw_apply <key> <value> <min> <max>: append to vrec.conf if the key is not there yet
        local key=$1 val=$2 lo=$3 hi=$4
        [ -n "$val" ] || return 0
        [ "$val" -ge "$lo" ] 2>/dev/null && [ "$val" -le "$hi" ] 2>/dev/null || {
            log "hw: $key=$val is outside $lo..$hi, not applied"; return 0; }
        if grep -q "^[[:space:]]*$key=" $vc 2>/dev/null; then
            log "hw: $key is already set in vrec.conf, factory value ($val) not applied"
        else
            echo "$key=$val" >> $vc && log "hw: applied $key=$val (from the factory hw.conf)"
        fi
    }
    hw_apply ptz_pan_steps  "$pan"  100 8000
    # The factory 1200 exceeds the real travel: end stop at ~1115 (measured 2026-12-29), beyond it the step count drifts off.
    [ "$tilt" = 1200 ] && tilt=1100
    hw_apply ptz_tilt_steps "$tilt"  50 8000
    return 0
}

local_late() {
    # Camera type detection (factory hw.conf) — before start.sh launches the application.
    hw_detect

    # Diagnostics to the card: there may be no shell on the camera, the data is viewed on a PC.
    # The contents are for this hardware (Fullhan modules, ARC coprocessor, cv2003 sensor, motors).
    {
        # uptime — builtin read, not cut: the stock busybox has no cut/tr/head (checked on a
        # live camera). Here our busybox is already installed, but diag must be written without it too.
        read _up _rest < /proc/uptime 2>/dev/null
        echo "== $(date) uptime $_up"
        echo "== /proc/cmdline";  cat /proc/cmdline
        echo "== /proc/mtd";      cat /proc/mtd
        echo "== /proc/mounts";   cat /proc/mounts
        echo "== free";           free
        echo "== lsmod";          lsmod
        echo "== /dev (media)";   ls -l /dev/vmm_userdev /dev/rtxbus /dev/media_process \
                                        /dev/isp /dev/enc /dev/jpeg /dev/nna /dev/bgm \
                                        /dev/motor-0 /dev/motor-1 2>&1
        echo "== mmz";            cat /proc/mmz 2>&1
        echo "== chip";           cat /proc/driver/isp 2>&1 | head -n 20
        echo "== dmesg sensor";   dmesg | grep -iE "sensor|cv2003|i2c|mipi|isp"
        echo "== dmesg arc";      dmesg | grep -iE "xbus|arc|rtthread"
        echo "== eth0";           echo "carrier: $(cat /sys/class/net/eth0/carrier 2>&1)"
                                  ifconfig eth0 2>&1; route -n 2>&1; cat /etc/resolv.conf 2>&1
        # iwconfig, fuser, head and id are absent from the stock busybox — they come from our
        # bin/busybox; without it these lines will say "not found", and the rest of diag remains.
        # Verified on a live camera: without our busybox exactly 5 lines out of 18 sections degrade.
        echo "== wifi";           ifconfig wlan0 2>&1; iwconfig wlan0 2>&1
        echo "== listeners";      netstat -lnp 2>&1
        echo "== /etc users";     ls -la /etc/passwd /etc/shadow /etc/group; id
                                  grep -E ' / | /etc' /proc/mounts
        echo "== /tmp/bin";       ls -la /tmp/bin 2>&1 | head -n 20
        echo "== watchdog";       ls -l /dev/watchdog 2>&1; fuser /dev/watchdog 2>&1
        echo "== processes";      ps
    } > $CUSTOM/diag.txt 2>&1
    log "diag written to $CUSTOM/diag.txt"

    # ---------- recordings partition: mmcblk0p2 → /mnt/rec ----------
    # The SD card is split by custom/tools/mksd.sh into two FAT32 partitions: p1 (CAMSYS, 1 GiB) is
    # the system, mounted by the entry point; p2 (CAMREC, the rest) is video and photos.
    # Why separate: recording goes on constantly and tears the filesystem on power loss, and repairing
    # 116 GB takes long — the system files on p1 are not put at risk by this.
    #
    # Mounted in the background: a filesystem check on such a card takes minutes, and there is no reason to hold
    # the application start for it. Until the partition is ready, there is no /tmp/rec.ready — the application
    # (core.h: REC_READY) simply does not record, rather than recording past it, into the rootfs root.
    # Without p2 (old single-partition layout) — fall back to a directory inside p1, so that the camera
    # stays usable; there is little space there, so the log says so explicitly.
    REC_DEV=/dev/mmcblk0p2
    REC_DIR=/mnt/rec

    # The page takes recordings and thumbnails as static /rec/... (www/index.html: recUrl): busybox httpd serves
    # files with Range. For this the partition is visible at the site root too. Without this the archive looks empty although the files exist.
    rec_www() {
        _www=$CUSTOM/app/www/rec
        [ -d $CUSTOM/app/www ] || return 0
        grep -q " $_www " /proc/mounts && return 0
        mkdir -p $_www && mount -o bind $REC_DIR $_www || log "rec: bind $REC_DIR on $_www FAILED"
    }

    rec_mount() {
        rm -f /tmp/rec.ready
        # The stock busybox has no fsck.fat, and ours was not built with it either (it requires
        # dosfstools, not an applet). So the filesystem is not repaired: we mount it as is, and on errors the
        # kernel remounts it ro itself (errors=remount-ro). If after abnormal
        # power-offs the partition starts going ro — repair on a PC (fsck.vfat -a) or
        # add dosfstools to the build.
        mkdir -p $REC_DIR
        if mount -t vfat -o noatime,nodiratime,errors=remount-ro $REC_DEV $REC_DIR; then
            mkdir -p $REC_DIR/video $REC_DIR/photo
            echo $REC_DIR > /tmp/rec.ready
            rec_www
            logger -t rec "$REC_DEV mounted on $REC_DIR, free $(df -h $REC_DIR | awk 'NR==2{print $4}')" 2>/dev/null
            log "rec: $REC_DEV on $REC_DIR, free $(df -h $REC_DIR | awk 'NR==2{print $4}')"
        else
            log "rec: mount $REC_DEV FAILED, nowhere to write recordings"
        fi
    }

    if [ -b $REC_DEV ]; then
        if grep -q "^$REC_DEV " /proc/mounts; then
            # Already mounted (repeated run of start.sh) — just give out the path.
            mkdir -p $REC_DIR/video $REC_DIR/photo 2>/dev/null
            echo $REC_DIR > /tmp/rec.ready
            rec_www
            log "rec: $REC_DEV is already mounted on $REC_DIR"
        else
            rec_mount > /dev/null 2>&1 &
            log "rec: mounting $REC_DEV on $REC_DIR in the background"
        fi
    else
        # Card with one partition: we keep compatibility with the old layout.
        REC_DIR=$CUSTOM/app/vrec
        if mkdir -p $REC_DIR/video $REC_DIR/photo 2>/dev/null; then
            echo $REC_DIR > /tmp/rec.ready
            rec_www
            log "rec: no $REC_DEV, writing to $REC_DIR on the system partition (little space; partition the card with custom/tools/mksd.sh)"
        else
            log "rec: cannot create $REC_DIR, nowhere to write recordings"
        fi
    fi

    return 0
}
