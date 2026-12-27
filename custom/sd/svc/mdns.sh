#!/tmp/bin/sh
# svc/mdns.sh — объявление в сети по mDNS (ROADMAP 3.3): камера открывается по имени, http://st426.local. Вызывают start.sh, eth.sh и HTTP API.
#
#   mdns.sh start | restart   по MDNS, HOSTNAME, HTTP_PORT из etc/net.conf и RTSP из app/vrec.conf
#   mdns.sh stop
#   mdns.sh status            состояние одной строкой JSON
#
# Демон — mdnsd (github.com/troglobit/mdnsd, тот же, что пакет OpenIPC mdnsd-openipc), статический,
# с карты: custom/bin/mdnsd, собирает custom/tools/build_mdnsd.sh. Отвечает на запросы A <имя>.local (камера
# открывается как http://<имя>.local/ из Windows 10+, macOS, iOS, Linux с avahi/systemd-resolved, Android 12+)
# и объявляет службы DNS-SD: _http._tcp, _rtsp._tcp, _ssh._tcp (их видят avahi-browse, dns-sd, Bonjour Browser).
# Работает на всех интерфейсах с multicast (eth0, wlan0 в sta и ap); новые интерфейсы и смену адреса находит
# сам, опрашивая их раз в несколько секунд. Сообщения — в syslog (тег mdnsd).
# MDNS_UNICAST=1 (по умолчанию) — mdnsd -U: каждый ответ ещё и unicast спросившему. Нужно, когда роутер не
# пропускает multicast из кабеля в Wi-Fi (ASUS: Windows по Wi-Fi спрашивает, ответ не доходит). 0 — только по RFC.
# Имя занято другим устройством — mdnsd добавляет к нему суффикс (-2, -3, …), см. syslog.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM не зашивается: берём из окружения (его экспортирует start.sh), иначе — от пути скрипта.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
BIN=$CUSTOM/bin/mdnsd
D=/tmp/mdns.d

log() { logger -t mdns "$*"; }
if [ -r $CUSTOM/lib/json.sh ]; then . $CUSTOM/lib/json.sh     # js, jsn
else logger -t mdns "no $CUSTOM/lib/json.sh: strings in JSON will be empty"; js() { printf '""'; }; jsn() { echo null; }
fi

conf() {
    MDNS=1 MDNS_UNICAST=1 HOSTNAME= HTTP_PORT=80
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > /tmp/mdns.conf.$$ && . /tmp/mdns.conf.$$
        rm -f /tmp/mdns.conf.$$
    fi
    [ -n "$HOSTNAME" ] || HOSTNAME=$(hostname)
    # RTSP: vrec слушает rtsp_port (по умолчанию 554, 0 — выключен), путь rtsp_path (по умолчанию stream).
    RTSP_PORT=554 RTSP_PATH=stream
    if [ -f $CUSTOM/app/vrec.conf ]; then
        eval "$(tr -d '\r' < $CUSTOM/app/vrec.conf | sed -n \
            -e 's/^rtsp_port=\([0-9]*\)$/RTSP_PORT=\1/p' -e 's/^rtsp_path=\([A-Za-z0-9._\/-]*\)$/RTSP_PATH=\1/p')"
    fi
    grep -q "^APP=.*vrec" $CUSTOM/app/app.conf 2>/dev/null || RTSP_PORT=0
}

running() { pidof mdnsd > /dev/null; }

# Файлы служб для mdnsd: одна служба на файл; name не задан — берётся имя хоста (-H), к нему же A-запись.
services() {
    rm -rf $D
    mkdir -p $D
    [ -n "$HTTP_PORT" ] && printf 'type _http._tcp\nport %s\ntxt path=/\n' "$HTTP_PORT" > $D/http.service
    [ "$RTSP_PORT" != 0 ] && printf 'type _rtsp._tcp\nport %s\ntxt path=/%s\n' "$RTSP_PORT" "$RTSP_PATH" > $D/rtsp.service
    pidof dropbear > /dev/null && printf 'type _ssh._tcp\nport 22\n' > $D/ssh.service
    # Без единой службы mdnsd не отвечает и на A-запрос имени.
    [ -n "$(ls $D)" ] || printf 'type _device-info._tcp\nport 0\ntxt model=st426\n' > $D/device-info.service
}

do_stop() {
    running || return 0
    killall mdnsd 2>/dev/null
    local i=0
    while running && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
    running && killall -9 mdnsd 2>/dev/null
    log "stopped"
}

do_start() {
    conf
    do_stop
    rm -f /var/run/mdnsd.pid
    if [ "$MDNS" != 1 ]; then
        log "off (MDNS=$MDNS in net.conf)"
        return 0
    fi
    [ -x $BIN ] || { log "no $BIN"; return 1; }
    services
    # mdnsd уходит в фон сам, пишет в syslog. TTL пакетов 1 (только своя подсеть) — по умолчанию.
    # -U (свой патч 0003): ответ ещё и unicast тому, кто спросил — роутер может не пропускать multicast из кабеля в Wi-Fi.
    if $BIN -H "$HOSTNAME" $([ "$MDNS_UNICAST" = 1 ] && echo -U) $D 9>&-; then   # 9 — блокировка, демону не наследовать
        log "on as $HOSTNAME.local: $(ls $D | sed 's/\.service//' | tr '\n' ' ' | sed 's/ $//')"
    else
        log "mdnsd FAILED"
        return 1
    fi
}

do_status() {
    conf
    printf '{"on":%s,"running":%s,"name":%s,"services":%s}\n' \
        $([ "$MDNS" = 1 ] && echo true || echo false) $(running && echo true || echo false) \
        "$(js "$HOSTNAME.local")" "$(js "$(ls $D 2>/dev/null | sed 's/\.service//' | tr '\n' ' ' | sed 's/ $//')")"
}

# start/stop под блокировкой: одновременный запуск (start.sh и eth.sh) иначе даёт два демона.
lock() { exec 9> /tmp/mdns.lock; flock 9; }

case "$1" in
start|restart) lock; do_start ;;
stop)    lock; do_stop ;;
status)  do_status ;;
*)  echo "usage: $0 start|restart|stop|status" >&2; exit 2 ;;
esac
