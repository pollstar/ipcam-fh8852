#!/tmp/bin/sh
# <CUSTOM>/svc/logsd.sh — copy of the logs from RAM to the SD card, started by start.sh in the background (setsid).
#
# The logs live in tmpfs: /tmp/app.log (vrec, run.sh) and /var/log/messages (syslogd). Once every LOG_PERIOD seconds
# new lines are appended to the card in chunks of LOG_LINES lines. The root is the recordings partition from
# /tmp/rec.ready (provided by start.local.sh), on ST426 it is p2 /mnt/rec:
#   /mnt/rec/log/b00042/app-00001.log, app-00002.log, ... sys-00001.log, ...
# b00042 — boot number (before NTP the clock shows 1970, boots cannot be told apart by time).
# While the card is not ready (/tmp/rec.ready), lines accumulate in RAM and go to the card when it appears.
# Old boots are deleted when the log directory exceeds LOG_KEEP_MB.
# /tmp/app.log is limited to LOG_RAM_KB: beyond that it is moved to /tmp/app.log.1 and truncated (like syslogd -s -b 1).
# Lines that left RAM without reaching the card are counted: lost_ev (occurrences) and lost_ln (lines) — to syslog
# and /tmp/logsd.state. They are lost when the file in RAM has changed more than once within LOG_PERIOD (the number of lines
# is then a lower estimate) or when the file changed and there is no card yet (the number is exact).
#
# Settings — custom/etc/log.conf, re-read every cycle: LOG_SD=0 turns off writing to the card without
# a restart (API: POST /cgi-bin/api/logsd?on=0|1). Its own log goes to syslog, tag logsd.
# CUSTOM is not hard-coded: every board has its own (V851SE: /media/custom, ST426: /mnt/sdcard/custom).
# Taken from the environment (start.sh exports it), otherwise from the script path: svc/ is inside CUSTOM.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
CONF=$CUSTOM/etc/log.conf
STATE=/tmp/logsd.state          # for the API: whether enabled, where it writes
APPLOG=/tmp/app.log
SYSLOG=/var/log/messages
PATH=/tmp/bin:$PATH
export LC_ALL=C                 # awk length() is bytes

say() { logger -t logsd "$*"; }

conf() {
    LOG_SD=1 LOG_LINES=200 LOG_PERIOD=10 LOG_KEEP_MB=200 LOG_RAM_KB=128
    [ -f $CONF ] && tr -d '\r' < $CONF > /tmp/log.conf && . /tmp/log.conf
    case "$LOG_LINES" in ''|*[!0-9]*|0) LOG_LINES=200 ;; esac
    case "$LOG_PERIOD" in ''|*[!0-9]*|0) LOG_PERIOD=10 ;; esac
    case "$LOG_KEEP_MB" in ''|*[!0-9]*) LOG_KEEP_MB=200 ;; esac
    case "$LOG_RAM_KB" in ''|*[!0-9]*) LOG_RAM_KB=128 ;; esac
}

# Source state (prefixed variables): ino — file inode, off — how many bytes already sent,
# n — number of the current chunk, c — lines in it.
app_ino= app_off=0 app_n=1 app_c=0
sys_ino= sys_off=0 sys_n=1 sys_c=0
lost_ev=0 lost_ln=0

# lost <prefix> <lines> <why>
lost() {
    lost_ev=$((lost_ev + 1)) lost_ln=$((lost_ln + $2))
    say "$1: lost $2 lines ($3); $lost_ln lines lost in $lost_ev cases since boot"
}

# lines_from <file> <from byte>: how many lines the file has after byte off.
lines_from() { tail -c +$(($2 + 1)) "$1" 2>/dev/null | wc -l; }

# ship <file> <from byte> <to byte> <prefix>: file lines [off, end) → chunks on the card.
# An incomplete last line (without \n) is not taken. Updates ${p}_n, ${p}_c; prints the number of bytes sent.
ship() {
    tail -c +$(($2 + 1)) "$1" 2>/dev/null | head -c $(($3 - $2)) | awk -v dir="$DIR" -v pre="$4" \
        -v n="$(eval echo \$${4}_n)" -v c="$(eval echo \$${4}_c)" -v max="$LOG_LINES" -v L=$(($3 - $2)) '
        { used += length($0) + 1
          if (used > L) { used -= length($0) + 1; exit }
          if (c >= max) { close(f); n++; c = 0 }
          f = sprintf("%s/%s-%05d.log", dir, pre, n)
          print >> f; c++ }
        END { print used + 0, n, c }'
}

# pump <prefix> <file> <rotated file>: send what is new; on an inode change — first the tail of the old one.
pump() {
    p=$1 f=$2 old=$3
    set -- $(stat -c '%i %s' "$f" 2>/dev/null)
    ino=${1:-0} size=${2:-0}
    eval "pino=\$${p}_ino poff=\$${p}_off"
    if [ -n "$pino" ] && [ "$ino" != "$pino" ]; then           # file replaced (rotation, run.sh restart)
        set -- $(stat -c '%i %s' "$old" 2>/dev/null)
        oino=${1:-0} osize=${2:-0}
        if [ "$oino" != "$pino" ]; then
            # The file changed more than once: the rest of what was being read is lost (and possibly whole files
            # in between). Lower estimate — the same number of bytes in $old, by its average line length. $old itself is newer and not
            # sent: it goes to the card in full.
            est=0
            [ "$osize" -gt "$poff" ] && est=$(( (osize - poff) * $(wc -l < "$old") / osize ))
            lost $p $est "replaced more than once in $LOG_PERIOD s, estimate"
            poff=0
        fi
        if [ "$osize" -gt "$poff" ]; then
            if [ -n "$DIR" ]; then
                ship "$old" "$poff" "$osize" $p > /tmp/logsd.out \
                    && read used n c < /tmp/logsd.out && eval "${p}_n=$n ${p}_c=$c" && wrote=1
            else
                lost $p "$(lines_from "$old" "$poff")" "replaced before the card is ready"
            fi
        fi
        poff=0
    fi
    [ "$size" -lt "$poff" ] && poff=0                           # truncated
    eval "${p}_ino=$ino"
    if [ -z "$DIR" ]; then                                      # no card — accumulate in RAM
        eval "${p}_off=$poff"
        return
    fi
    if [ "$size" -gt "$poff" ]; then
        ship "$f" "$poff" "$size" $p > /tmp/logsd.out && read used n c < /tmp/logsd.out
        poff=$((poff + used))
        eval "${p}_n=$n ${p}_c=$c"
        [ "$used" -gt 0 ] && wrote=1
    fi
    eval "${p}_off=$poff"
}

# The log directory exceeds LOG_KEEP_MB — delete old boots; if only the current one is left — its old chunks.
trim() {
    [ "$LOG_KEEP_MB" -gt 0 ] || return
    while [ "$(du -sk "$ROOT" | cut -f1)" -gt $((LOG_KEEP_MB * 1024)) ]; do
        oldest=$(ls -d "$ROOT"/b[0-9]* 2>/dev/null | head -n1)
        if [ -n "$oldest" ] && [ "$oldest" != "$DIR" ]; then
            rm -rf "$oldest"
            say "removed $oldest (log over $LOG_KEEP_MB MB)"
        else
            f=$(ls "$DIR"/*.log 2>/dev/null | sort -t- -k2 | head -n1)
            [ -n "$f" ] || break
            case "$f" in */app-$(printf %05d $app_n).log|*/sys-$(printf %05d $sys_n).log) break ;; esac
            rm -f "$f"
        fi
    done
}

# Directory of this boot on the card: when the card first appears.
open_dir() {
    ROOT=$(cat /tmp/rec.ready)/log
    mkdir -p "$ROOT" || return 1
    b=$(cat "$ROOT/last_boot" 2>/dev/null)
    case "$b" in ''|*[!0-9]*) b=0 ;; esac
    b=$((b + 1))
    echo $b > "$ROOT/last_boot"
    DIR=$ROOT/$(printf b%05d $b)
    mkdir -p "$DIR" || return 1
    say "logs to $DIR, $LOG_LINES lines per file"
    trim
}

DIR= ROOT= on=
while :; do
    conf
    if [ "$LOG_SD" = 1 ]; then
        if [ -z "$DIR" ] && [ -f /tmp/rec.ready ]; then
            open_dir || DIR=
        fi
        [ "$on" = 1 ] || { [ -n "$on" ] && say "on"; on=1; }
        echo "{\"on\":true,\"dir\":\"${DIR}\",\"lines\":$LOG_LINES,\"period\":$LOG_PERIOD,\"lost\":$lost_ev,\"lost_lines\":$lost_ln}" > $STATE
        wrote= nb_app=$app_n nb_sys=$sys_n
        pump app $APPLOG $APPLOG.1
        pump sys $SYSLOG $SYSLOG.0
        if [ -n "$wrote" ]; then
            sync
            [ "$app_n" != "$nb_app" ] || [ "$sys_n" != "$nb_sys" ] && trim
        fi
    else
        # Disabled: do not send, but mark everything as read — after enabling only new lines will go.
        [ "$on" = 0 ] || { [ -n "$on" ] && say "off"; on=0; }
        echo "{\"on\":false,\"dir\":\"${DIR}\",\"lines\":$LOG_LINES,\"period\":$LOG_PERIOD,\"lost\":$lost_ev,\"lost_lines\":$lost_ln}" > $STATE
        for p in app sys; do
            [ $p = app ] && f=$APPLOG || f=$SYSLOG
            set -- $(stat -c '%i %s' $f 2>/dev/null)
            eval "${p}_ino=${1:-0} ${p}_off=${2:-0}"
        done
    fi
    # RAM: /tmp/app.log no larger than LOG_RAM_KB. Copy to .1 and truncate; what was not sent is sent from the copy.
    size=$(stat -c %s $APPLOG 2>/dev/null || echo 0)
    if [ "$size" -gt $((LOG_RAM_KB * 1024)) ]; then
        cp $APPLOG $APPLOG.1 && : > $APPLOG     # vrec writes with O_APPEND, after truncation — from the beginning
        # What was appended after stat made it into the copy — send it from there.
        if [ -n "$DIR" ] && [ "$on" = 1 ]; then
            s1=$(stat -c %s $APPLOG.1)
            if [ "$s1" -gt "$app_off" ]; then
                ship $APPLOG.1 "$app_off" "$s1" app > /tmp/logsd.out && read used n c < /tmp/logsd.out \
                    && app_n=$n app_c=$c
            fi
        elif [ "$on" = 1 ]; then                # no card: what was not sent from the copy will not go out any more
            lost app "$(lines_from $APPLOG.1 "$app_off")" "over LOG_RAM_KB before the card is ready"
        fi
        app_ino=$(stat -c %i $APPLOG) app_off=0
    fi
    sleep "$LOG_PERIOD"
done
