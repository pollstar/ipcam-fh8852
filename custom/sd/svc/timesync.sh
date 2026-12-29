#!/tmp/bin/sh
# custom/timesync.sh — camera clock (ROADMAP_SD 4.4). Called by start.sh and the HTTP API (/cgi-bin/api/time).
#
#   timesync.sh start | restart    by TIME_MODE from etc/net.conf (first stops what is running)
#   timesync.sh stop               stop ntpd and HTTP polling
#   timesync.sh set <unix-time>    set the clock manually
#   timesync.sh status             state as one line of JSON (for the API)
#   timesync.sh step|stratum|periodic|unsync   how ntpd -S calls the script (action is the first argument)
#   timesync.sh http-loop          background HTTP polling (launched by start)
#
# TIME_MODE=auto: internet available — time from NTP (busybox ntpd, NTP servers), if not — from the Date header
# of an HTTP response (HTTP_TIME, gw — default gateway, usually the router; accuracy ~1 s). The camera may be cut off from
# the internet (the router's parental control answers "Server: pc_block"), and the router itself does not serve NTP.
# A synchronized ntpd calls -S at least once every 11 min; while the last event is fresher than 30 min,
# HTTP does not touch the clock. TIME_MODE=manual: ntpd and HTTP do not run, the time is set via the API (set).
#
# On this network (checked on a live camera 2026-12-20): external NTP is NOT blocked, DNS is served by the router.
# Both paths worked, and in exactly the order the service is designed for:
#   0 s   start: clock at 1970, ntpd is still collecting samples (stratum 16, "no valid datapoints")
#   ~5 s  the HTTP Date from the gateway set the time (in the log: "clock set from http://192.168.0.1/,
#         was off by 31600255 s") — source "http"
#   ~2 min ntpd synchronized (stratum 3) and keeps accuracy itself from then on — source "ntp",
#         HTTP polling switches to a check once every 5 min (ntp_ok)
# That is, the time is correct seconds after start, not minutes, and it is not coarse either.
#
# The RTC on this camera is NOT FUNCTIONAL (checked on a live camera 2026-12-20). There is a driver
# (fh_rtc, /dev/rtc 253,0, /sys/class/rtc/rtc0), but the hardware block does not respond — at
# boot the kernel writes "rtc powerfailed !", "rtc GET CORE REG TIMEOUT", "rtc get time:rtc core busy",
# then "fh rtc get time error ffffffff". The clock stands still: three hwclock -r reads with pauses give
# the same time (year 2059 — garbage), and hwclock -w returns rc=0, but the written time
# does not get into the RTC. It seems the RTC domain has no power of its own (there is no battery on the board).
# So hwclock is not called here: it is of no use, and it writes no errors to the log (rc=0).
# Consequence: the clock starts from 1970 after EVERY reboot, not only after a power cycle —
# until the first network synchronization there is no time.
# (The V851SE had a working sunxi-rtc that survived reboot — hence the difference from the common variant.)
#
# State: /tmp/time.src — "<source> <uptime> [details]" (ntp, http, manual, preset),
# /tmp/time.ntp — uptime of the last event of a synchronized ntpd.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM — root of our own stuff on the media. Every board has its own (V851SE: /media/custom,
# ST426: /mnt/sdcard/custom), so it is not hard-coded: taken from the environment (start.sh exports it),
# otherwise computed from the path of the script itself — svc/ is inside CUSTOM, that is,
# one level up. ${0%/*} is dirname by shell means.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
SELF=$CUSTOM/svc/timesync.sh    # for ntpd -S and the background http-loop: we call ourselves by full path
SRC=/tmp/time.src
NTPOK=/tmp/time.ntp
PIDF=/tmp/timesync.pid
NTP_FRESH=1800
SANE=1700000000             # earlier than this — the clock is not set (no RTC, the camera starts from 1970)

conf() {
    TIME_MODE=auto NTP="pool.ntp.org" HTTP_TIME=gw
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > /tmp/time.conf.$$ && . /tmp/time.conf.$$
        rm -f /tmp/time.conf.$$
    fi
    case "$TIME_MODE" in manual) ;; *) TIME_MODE=auto ;; esac
}

# Uptime seconds without the fraction. Via builtin read, not cut: the service may be called
# from the API or ntpd in an environment where /tmp/bin is not yet/no longer in PATH, while read is always there.
up() { local _u _r; read _u _r < /proc/uptime; echo "${_u%.*}"; }

mark() {    # mark <source> [details]: record the source
    # Without hwclock: the RTC on this board does not work (see header) — the write silently does not get through.
    echo "$1 $(up) $2" > $SRC
}

ntp_ok() {
    local t
    t=$(cat $NTPOK 2>/dev/null) || return 1
    [ $(($(up) - t)) -lt $NTP_FRESH ]
}

# Time from the Date header. The clock is set only if it differs by more than 2 s.
http_time() {   # http_time <url>... ; "gw" — default gateway
    local u url d t now
    for u in "$@"; do
        url=$u
        if [ "$u" = gw ]; then
            url=$(ip route 2>/dev/null | awk '/^default/ { print $3; exit }')
            [ -n "$url" ] || continue
            url=http://$url/
        fi
        d=$(wget -q -S -O /dev/null -T 5 "$url" 2>&1 | sed -n 's/^ *[Dd]ate: *//p' | tr -d '\r' | head -n1)
        t=$(date -u -D '%a, %d %b %Y %H:%M:%S' -d "${d% GMT}" +%s 2>/dev/null) || continue
        [ "$t" -gt $SANE ] || continue
        ntp_ok && return 0      # ntpd made it while we waited for the answer
        now=$(date +%s)
        if [ $((t - now)) -gt 2 ] || [ $((now - t)) -gt 2 ]; then
            date -u -s "@$t" > /dev/null && logger -t timesync "clock set from $url: $d (was off by $((t - now)) s)"
        fi
        mark http "$url"
        return 0
    done
    return 1
}

# HTTP polling: with no answer — every 5 s for the first minute (the network is still coming up), then every 30 s;
# after success — once an hour; while NTP works — only a check once every 5 min.
http_loop() {
    local n=0
    while :; do
        if ntp_ok; then sleep 300
        elif http_time $HTTP_TIME; then sleep 3600
        elif [ $((n += 1)) -le 12 ]; then sleep 5
        else
            [ $n -eq 13 ] && logger -t timesync "no Date from $HTTP_TIME for a minute, retrying every 30 s"
            sleep 30
        fi
    done
}

do_stop() {
    local p i
    p=$(cat $PIDF 2>/dev/null) && kill "$p" 2>/dev/null
    rm -f $PIDF $NTPOK
    p=$(pidof ntpd) && kill $p 2>/dev/null
    i=0
    while pidof ntpd > /dev/null && [ $((i += 1)) -le 10 ]; do sleep 0.1; done
    return 0
}

do_start() {
    local peers s
    conf
    do_stop
    # Source "rtc" from the common variant is impossible here (no RTC), but the clock may already be
    # set manually or by a previous run of the service — then the source is unknown.
    [ -f $SRC ] || { [ "$(date +%s)" -gt $SANE ] && mark preset; }
    if [ $TIME_MODE = manual ]; then
        logger -t timesync "manual time, ntpd and HTTP off"
        return 0
    fi
    if [ -n "$NTP" ]; then
        peers=
        for s in $NTP; do peers="$peers -p $s"; done
        # Server names that did not resolve at start ntpd retries itself.
        ntpd -S "$SELF" $peers || logger -t timesync "ntpd FAILED"
    fi
    if [ -n "$HTTP_TIME" ]; then
        "$SELF" http-loop < /dev/null > /dev/null 2>&1 &
        echo $! > $PIDF
    fi
    logger -t timesync "auto time: NTP '$NTP', HTTP Date '$HTTP_TIME'"
}

if [ -r $CUSTOM/lib/json.sh ]; then . $CUSTOM/lib/json.sh     # js, jsn
else logger -t timesync "no $CUSTOM/lib/json.sh: strings in JSON will be empty"; js() { printf '""'; }; jsn() { echo null; }
fi

do_status() {
    local src at det ago ntpok
    conf
    # The file check is mandatory: on redirection from a nonexistent file the shell prints
    # "cannot open ..." BEFORE 2>/dev/null takes effect, and it gets into the API response.
    [ -f $SRC ] && read src at det < $SRC
    ago=null
    [ -n "$at" ] && ago=$(($(up) - at))
    ntpok=false
    ntp_ok && ntpok=true
    printf '{"mode":"%s","time":%s,"epoch":%s,"tz":%s,"set":%s,"source":%s,"source_detail":%s,"synced_ago":%s,"ntp":%s,"ntp_running":%s,"ntp_synced":%s,"http":%s,"http_running":%s}\n' \
        $TIME_MODE "$(js "$(date '+%Y-%m-%d %H:%M:%S %Z')")" "$(date +%s)" "$(js "$TZ")" \
        "$([ "$(date +%s)" -gt $SANE ] && echo true || echo false)" \
        "$([ -n "$src" ] && js "$src" || echo null)" "$(js "$det")" $ago "$(js "$NTP")" \
        "$(pidof ntpd > /dev/null && echo true || echo false)" $ntpok "$(js "$HTTP_TIME")" \
        "$(p=$(cat $PIDF 2>/dev/null) && kill -0 "$p" 2>/dev/null && echo true || echo false)"
}

case "$1" in
start|restart) do_start ;;
stop)       do_stop ;;
set)
    case "$2" in ''|*[!0-9]*) echo "usage: $0 set <unix-time>" >&2; exit 2 ;; esac
    [ "$2" -gt $SANE ] || { echo "time before 2023" >&2; exit 2; }
    date -u -s "@$2" > /dev/null || exit 1
    logger -t timesync "clock set manually: $(date)"
    mark manual
    ;;
status)     do_status ;;
http-loop)  conf; http_loop ;;
step|stratum|periodic|unsync)    # ntpd -S; the environment has stratum, offset, poll_interval
    case "$1" in
    unsync) rm -f $NTPOK; logger -t timesync "ntpd lost sync" ;;
    *)
        up > $NTPOK
        mark ntp "stratum ${stratum:-?}"
        [ "$1" = step ] && logger -t timesync "clock stepped by ntpd, offset ${offset:-?} s"
        ;;
    esac
    ;;
*)  echo "usage: $0 start|restart|stop|set <unix-time>|status" >&2; exit 2 ;;
esac
