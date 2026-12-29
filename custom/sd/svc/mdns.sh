#!/tmp/bin/sh
# svc/mdns.sh — network announcement over mDNS (ROADMAP 3.3): the camera opens by name, http://st426.local. Called by start.sh, eth.sh and the HTTP API.
#
#   mdns.sh start | restart   by MDNS, HOSTNAME, HTTP_PORT from etc/net.conf and RTSP from app/vrec.conf
#   mdns.sh stop
#   mdns.sh status            state as one line of JSON
#
# The daemon is mdnsd (github.com/troglobit/mdnsd, the same as the OpenIPC package mdnsd-openipc), static,
# from the SD card: custom/bin/mdnsd, built by custom/tools/build_mdnsd.sh. Answers A <name>.local queries (the camera
# opens as http://<name>.local/ from Windows 10+, macOS, iOS, Linux with avahi/systemd-resolved, Android 12+)
# and announces DNS-SD services: _http._tcp, _rtsp._tcp, _ssh._tcp (seen by avahi-browse, dns-sd, Bonjour Browser).
# Works on all interfaces with multicast (eth0, wlan0 in sta and ap); it finds new interfaces and address changes
# itself by polling them every few seconds. Messages go to syslog (tag mdnsd).
# MDNS_UNICAST=1 (default) — mdnsd -U: each answer is also sent unicast to the asker. Needed when the router does not
# pass multicast from cable to Wi-Fi (ASUS: Windows asks over Wi-Fi, the answer does not arrive). 0 — RFC only.
# Name taken by another device — mdnsd adds a suffix to it (-2, -3, …), see syslog.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM is not hard-coded: taken from the environment (start.sh exports it), otherwise from the script path.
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
    # RTSP: vrec listens on rtsp_port (default 554, 0 — off), path rtsp_path (default stream).
    RTSP_PORT=554 RTSP_PATH=stream
    if [ -f $CUSTOM/app/vrec.conf ]; then
        eval "$(tr -d '\r' < $CUSTOM/app/vrec.conf | sed -n \
            -e 's/^rtsp_port=\([0-9]*\)$/RTSP_PORT=\1/p' -e 's/^rtsp_path=\([A-Za-z0-9._\/-]*\)$/RTSP_PATH=\1/p')"
    fi
    grep -q "^APP=.*vrec" $CUSTOM/app/app.conf 2>/dev/null || RTSP_PORT=0
}

running() { pidof mdnsd > /dev/null; }

# Service files for mdnsd: one service per file; name not set — the host name (-H) is taken, the A record goes to it too.
services() {
    rm -rf $D
    mkdir -p $D
    [ -n "$HTTP_PORT" ] && printf 'type _http._tcp\nport %s\ntxt path=/\n' "$HTTP_PORT" > $D/http.service
    [ "$RTSP_PORT" != 0 ] && printf 'type _rtsp._tcp\nport %s\ntxt path=/%s\n' "$RTSP_PORT" "$RTSP_PATH" > $D/rtsp.service
    pidof dropbear > /dev/null && printf 'type _ssh._tcp\nport 22\n' > $D/ssh.service
    # Without a single service mdnsd does not answer the A query for the name either.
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
    # mdnsd goes to the background by itself, writes to syslog. Packet TTL 1 (own subnet only) — by default.
    # -U (our patch 0003): the answer also goes unicast to the asker — the router may not pass multicast from cable to Wi-Fi.
    if $BIN -H "$HOSTNAME" $([ "$MDNS_UNICAST" = 1 ] && echo -U) $D 9>&-; then   # 9 is the lock, not to be inherited by the daemon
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

# start/stop under a lock: a simultaneous launch (start.sh and eth.sh) otherwise gives two daemons.
lock() { exec 9> /tmp/mdns.lock; flock 9; }

case "$1" in
start|restart) lock; do_start ;;
stop)    lock; do_stop ;;
status)  do_status ;;
*)  echo "usage: $0 start|restart|stop|status" >&2; exit 2 ;;
esac
