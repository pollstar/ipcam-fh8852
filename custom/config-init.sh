#!/bin/sh
# Entry point of this camera → /tmp/etc/config/init (config partition, jffs2).
# Called from /usr/app/run.sh of the rebuilt appfs before debug-exit:
#     if [ -x ${configdir}/init ] ; then ${configdir}/init & fi
# It is edited in the writable config partition without reflashing.
#
# The entry point has exactly one task: mount the SD card and run from it
# ipcam-core/runtime/start.sh in the background, redirecting output to a file. All startup logic is
# in start.sh (common) and start.local.sh (platform-specific); it does not move here,
# because this file lives in flash and is the hardest to edit.
# The boundary — ipcam-core/doc/runtime.md → "Entry point".
#
# ROLLBACK PATH WITHOUT A SOLDERING IRON. On the V851SE the rollback is to remove the SD card (without it stock boots).
# Here the hook is cut into appfs and always runs, so there is no "remove the card" rollback
# in the same sense: without the card start.sh simply will not be found. Three ways to back out are provided,
# from soft to hard:
#   1) <card>/custom/disable — flag file: the card is in place, the own environment does not start;
#   2) no card / does not mount / no start.sh — exit silently, the camera reaches
#      the stock debug-exit (and with it telnet), as if there were no hook;
#   3) remove ${configdir}/init or drop its +x — the hook stops being called altogether
#      (edited over telnet, no reflashing needed).
# In all three cases the stock run.sh continues normally: ipcam does not start (debug),
# the network and telnetd:2360 are up before the hook — that is, the camera stays reachable.
#
# This file does NOTHING with passwords or system_wapper: both are temporary measures
# that moved from here to start.sh (users from etc/passwd.add + dropbear) and to
# start.local.sh (vendor processes). Closing the vendor holes entirely is stage 4.4.

CUSTOM_DIR=custom                      # directory of our own stuff on the SD card
SD_DEV=/dev/mmcblk0p1                  # SD card: one FAT32 partition (BUILD.md → "SD card")
SD_MNT=/mnt/sdcard                     # where we mount it (board.mk: paths like /mnt/sdcard/custom)
LOG=/tmp/custom.log

# Messages go to the UART: the hook's stdout goes nowhere, the console is the only thing visible while debugging.
# Timestamp — via builtin read, NOT via `cut -d' ' -f1 /proc/uptime`: the hook runs
# in the stock environment, before start.sh installs its own busybox, and the stock one has no cut,
# no tr, no head (checked on a live camera — with cut the log showed "[init ]" without the time).
say() {
    read _up _idle < /proc/uptime 2>/dev/null || _up=?
    msg="[init $_up] $*"
    [ -w /dev/console ] && echo "$msg" > /dev/console
    echo "$msg" >> $LOG 2>/dev/null
    return 0
}

# ---------- SD card ----------
# The stock run.sh does not mount the card at all: in the vendor setup ipcam did that via system_wapper
# (mount -t vfat /dev/mmcblk0p1), and we do not run ipcam. So we mount it ourselves.
# The node does not appear instantly: the mmc core brings up the card in parallel with run.sh.
if ! grep -q " $SD_MNT " /proc/mounts; then
    n=0
    while [ ! -b $SD_DEV ] && [ $n -lt 10 ]; do sleep 1; n=$((n+1)); done
    if [ ! -b $SD_DEV ]; then
        say "нет $SD_DEV, своё окружение не стартует (сток продолжается)"
        exit 0
    fi
    mkdir -p $SD_MNT
    # noatime: the card is slow as it is, and writes go on all the time.
    if ! mount -t vfat -o noatime,nodiratime $SD_DEV $SD_MNT 2>/dev/null; then
        say "mount $SD_DEV на $SD_MNT не удался, своё окружение не стартует"
        exit 0
    fi
    say "$SD_DEV смонтирован на $SD_MNT"
fi

CUSTOM=$SD_MNT/$CUSTOM_DIR

# ---------- rollback path ----------
# A flag file next to our own stuff: no need to remove the card, the own environment does not start.
# Created from a PC (with the card removed) or over telnet: touch /mnt/sdcard/custom/disable
if [ -f $CUSTOM/disable ]; then
    say "есть $CUSTOM/disable — своё окружение выключено"
    exit 0
fi

if [ ! -f $CUSTOM/start.sh ]; then
    say "нет $CUSTOM/start.sh — нечего запускать (залейте custom/tools/deploy.sh)"
    exit 0
fi

# ---------- start ----------
# In the background with redirection: run.sh must not wait for us, and the hook's stdout goes nowhere.
# start.sh itself duplicates its lines to /dev/console.
say "запускаю $CUSTOM/start.sh, лог $LOG"
sh $CUSTOM/start.sh >> $LOG 2>&1 &

exit 0
