#!/tmp/bin/sh
# custom/timesync.sh — часы камеры (ROADMAP_SD 4.4). Вызывают start.sh и HTTP API (/cgi-bin/api/time).
#
#   timesync.sh start | restart    по TIME_MODE из etc/net.conf (сначала останавливает то, что запущено)
#   timesync.sh stop               остановить ntpd и опрос HTTP
#   timesync.sh set <unix-время>   выставить часы вручную
#   timesync.sh status             состояние одной строкой JSON (для API)
#   timesync.sh step|stratum|periodic|unsync   так скрипт вызывает ntpd -S (действие — первый аргумент)
#   timesync.sh http-loop          фоновый опрос HTTP (запускает start)
#
# TIME_MODE=auto: есть интернет — время от NTP (busybox ntpd, серверы NTP), нет — из заголовка Date
# HTTP-ответа (HTTP_TIME, gw — шлюз по умолчанию, обычно роутер; точность ~1 с). Камере может быть закрыт
# интернет (родительский контроль роутера отвечает "Server: pc_block"), а сам роутер NTP не раздаёт.
# Синхронизированный ntpd вызывает -S не реже раза в 11 мин; пока последнее событие свежее 30 мин,
# HTTP часы не трогает. TIME_MODE=manual: ntpd и HTTP не работают, время ставят через API (set).
#
# В этой сети (проверено на живой камере 2026-12-20): внешний NTP НЕ закрыт, DNS раздаёт роутер.
# Оба пути отработали, и именно в том порядке, на который рассчитана служба:
#   0 с   старт: часы 1970, ntpd ещё набирает замеры (stratum 16, "no valid datapoints")
#   ~5 с  HTTP Date от шлюза выставил время (в логе: "clock set from http://192.168.0.1/,
#         was off by 31600255 s") — источник "http"
#   ~2 мин ntpd синхронизировался (stratum 3) и дальше держит точность сам — источник "ntp",
#         HTTP-опрос переходит на проверку раз в 5 мин (ntp_ok)
# То есть время верное через секунды после старта, а не через минуты, и при этом не грубое.
#
# RTC на этой камере НЕРАБОТОСПОСОБЕН (проверено на живой камере 2026-12-20). Драйвер есть
# (fh_rtc, /dev/rtc 253,0, /sys/class/rtc/rtc0), но аппаратный блок не отвечает — ядро при
# загрузке пишет "rtc powerfailed !", "rtc GET CORE REG TIMEOUT", "rtc get time:rtc core busy",
# дальше "fh rtc get time error ffffffff". Часы стоят: три чтения hwclock -r с паузами дают
# одно и то же время (2059 год — мусор), а hwclock -w возвращает rc=0, но записанное время
# в RTC не попадает. Похоже, у домена RTC нет своего питания (батарейки на плате нет).
# Поэтому hwclock здесь не вызывается: толку от него нет, а ошибки в лог он не пишет (rc=0).
# Следствие: часы идут с 1970 после КАЖДОЙ перезагрузки, не только при снятии питания, —
# до первой синхронизации по сети времени нет.
# (У V851SE был рабочий sunxi-rtc, переживавший reboot, — отсюда разница с общим вариантом.)
#
# Состояние: /tmp/time.src — "<источник> <uptime> [подробности]" (ntp, http, manual, preset),
# /tmp/time.ntp — uptime последнего события синхронизированного ntpd.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM — корень своего хозяйства на носителе. У каждой платы он свой (V851SE: /media/custom,
# ST426: /mnt/sdcard/custom), поэтому не зашивается: берём из окружения (его экспортирует
# start.sh), иначе вычисляем от пути самого скрипта — svc/ лежит внутри CUSTOM, то есть
# на уровень выше. ${0%/*} — dirname средствами шелла.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
SELF=$CUSTOM/svc/timesync.sh    # для ntpd -S и фонового http-loop: зовём себя по полному пути
SRC=/tmp/time.src
NTPOK=/tmp/time.ntp
PIDF=/tmp/timesync.pid
NTP_FRESH=1800
SANE=1700000000             # раньше — часы не выставлены (RTC не идёт, камера стартует с 1970)

conf() {
    TIME_MODE=auto NTP="pool.ntp.org" HTTP_TIME=gw
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > /tmp/time.conf.$$ && . /tmp/time.conf.$$
        rm -f /tmp/time.conf.$$
    fi
    case "$TIME_MODE" in manual) ;; *) TIME_MODE=auto ;; esac
}

# Секунды uptime без дробной части. Через builtin read, а не cut: служба может быть вызвана
# из API или ntpd в окружении, где /tmp/bin ещё/уже не в PATH, а read есть всегда.
up() { local _u _r; read _u _r < /proc/uptime; echo "${_u%.*}"; }

mark() {    # mark <источник> [подробности]: записать источник
    # Без hwclock: RTC на этой плате не работает (см. шапку) — запись молча не доходит.
    echo "$1 $(up) $2" > $SRC
}

ntp_ok() {
    local t
    t=$(cat $NTPOK 2>/dev/null) || return 1
    [ $(($(up) - t)) -lt $NTP_FRESH ]
}

# Время из заголовка Date. Часы ставятся, только если расходятся больше чем на 2 с.
http_time() {   # http_time <url>... ; "gw" — шлюз по умолчанию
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
        ntp_ok && return 0      # пока ждали ответ, успел ntpd
        now=$(date +%s)
        if [ $((t - now)) -gt 2 ] || [ $((now - t)) -gt 2 ]; then
            date -u -s "@$t" > /dev/null && logger -t timesync "clock set from $url: $d (was off by $((t - now)) s)"
        fi
        mark http "$url"
        return 0
    done
    return 1
}

# Опрос HTTP: без ответа — каждые 5 с первую минуту (сеть ещё поднимается), потом каждые 30 с;
# после успеха — раз в час; пока работает NTP — только проверка раз в 5 мин.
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
    # Источник "rtc" из общего варианта здесь невозможен (RTC не идёт), но часы могут быть уже
    # выставлены вручную или прошлым запуском службы — тогда источник неизвестен.
    [ -f $SRC ] || { [ "$(date +%s)" -gt $SANE ] && mark preset; }
    if [ $TIME_MODE = manual ]; then
        logger -t timesync "manual time, ntpd and HTTP off"
        return 0
    fi
    if [ -n "$NTP" ]; then
        peers=
        for s in $NTP; do peers="$peers -p $s"; done
        # Имена серверов, которые не разрешились при старте, ntpd пробует снова сам.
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
    # Проверка файла обязательна: при перенаправлении с несуществующего файла шелл печатает
    # "cannot open ..." ДО того, как подействует 2>/dev/null, и это попадает в ответ API.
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
step|stratum|periodic|unsync)    # ntpd -S; в окружении stratum, offset, poll_interval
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
