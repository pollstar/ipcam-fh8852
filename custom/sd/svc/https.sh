#!/tmp/bin/sh
# svc/https.sh — HTTPS (ROADMAP 3.3): the page at https://<camera>. A browser gives the microphone (intercom) only
# to an HTTPS page. Called by start.sh (after httpd), udhcpc.script (new address) and the HTTP API.
#
#   https.sh start | restart   lighttpd on HTTPS_PORT from etc/net.conf (empty or 0 — off)
#   https.sh stop
#   https.sh cert              reissue the certificate if it lacks a current name or address, and restart
#   https.sh status            state as one line of JSON
#
# lighttpd (custom/bin/lighttpd, built by custom/tools/build_https.sh) takes TLS and passes everything to busybox
# httpd at 127.0.0.1:HTTP_PORT: the page, CGI, Basic auth and WebRTC signalling are the same.
# Key and certificate are in etc/https on the card, like the SSH host key: ECDSA P-256, self-signed, for 30 years.
# The dates are fixed because the clock is in 1970 until the time arrives. The browser asks to accept the certificate
# once, and again when it is reissued.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM is not hard-coded: taken from the environment (start.sh exports it), otherwise from the script path.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
BIN=$CUSTOM/bin
D=$CUSTOM/etc/https
CONF=/tmp/lighttpd.conf
PID=/tmp/lighttpd.pid
LOG=/tmp/lighttpd.log

log() { logger -t https "$*"; }

conf() {
    HTTPS_PORT=443 HTTP_PORT=80 HOSTNAME=
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > /tmp/https.conf.$$ && . /tmp/https.conf.$$
        rm -f /tmp/https.conf.$$
    fi
    [ -n "$HOSTNAME" ] || HOSTNAME=$(hostname)
}

running() { [ -f $PID ] && kill -0 "$(cat $PID)" 2>/dev/null; }

names() {       # what the certificate must cover now: DNS:name DNS:name.local IP:a IP:b
    echo "DNS:$HOSTNAME DNS:$HOSTNAME.local"
    ip -4 -o addr show 2>/dev/null | awk '$2 != "lo" { sub(/\/.*/, "", $4); print "IP:" $4 }'
}

# 0 — the certificate is there and covers everything; 1 — a new one is issued; 2 — error.
# Addresses of the old certificate are kept (up to 8): at boot https.sh starts before DHCP answers, and the camera
# moves between cable and Wi-Fi. Otherwise every such change gave a new certificate, and the browser asked again.
cert() {
    have=$(cat $D/san 2>/dev/null)
    new=
    for n in $(names); do
        case ";$have;" in *";$n;"*) ;; *) new=1 ;; esac
    done
    [ -z "$new" ] && [ -s $D/cert.pem ] && [ -s $D/key.pem ] && return 0
    want=$({ names | tr ' ' '\n'; echo "$have" | tr ';' '\n' | grep '^IP:'; } |
        awk '!s[$0]++ && (!/^IP:/ || ++n <= 8)' | tr '\n' ';')
    want=${want%;}
    mkdir -p $D
    if [ ! -s $D/key.pem ]; then
        $BIN/gen_key type=ec ec_curve=secp256r1 format=pem filename=$D/key.pem.new > /dev/null &&
            mv -f $D/key.pem.new $D/key.pem || { log "gen_key FAILED"; return 2; }
    fi
    $BIN/cert_write selfsign=1 issuer_key=$D/key.pem issuer_name="CN=$HOSTNAME,O=ipcam-fh8852" \
        san="$want" not_before=20200101000000 not_after=20491231235959 md=SHA256 is_ca=0 max_pathlen=-1 \
        output_file=$D/cert.pem.new > /tmp/https.cert.log 2>&1 &&
        mv -f $D/cert.pem.new $D/cert.pem || { log "cert_write FAILED: $(tail -n2 /tmp/https.cert.log)"; return 2; }
    echo "$want" > $D/san
    sync
    log "new certificate for $want"
    return 1
}

start() {
    conf
    case "$HTTPS_PORT" in ''|0) log "HTTPS off (HTTPS_PORT)"; return 0 ;; esac
    [ -x $BIN/lighttpd ] || { log "no $BIN/lighttpd"; return 1; }
    running && return 0
    cert
    [ $? -le 1 ] || return 1
    cat > $CONF <<EOT
server.port = $HTTPS_PORT
server.bind = "0.0.0.0"
\$SERVER["socket"] == "[::]:$HTTPS_PORT" { ssl.engine = "enable" }
server.modules = ( "mod_mbedtls", "mod_proxy" )
server.document-root = "$CUSTOM/app/www"
server.pid-file = "$PID"
server.errorlog = "$LOG"
server.max-connections = 16
server.max-request-size = 2048
server.stream-request-body = 2
server.stream-response-body = 2
server.upload-dirs = ( "/tmp" )
ssl.engine = "enable"
ssl.pemfile = "$D/cert.pem"
ssl.privkey = "$D/key.pem"
proxy.server = ( "" => (( "host" => "127.0.0.1", "port" => $HTTP_PORT )) )
EOT
    : > $LOG
    if $BIN/lighttpd -f $CONF 2>> $LOG 9>&- && sleep 1 && running; then
        log "lighttpd on :$HTTPS_PORT -> httpd :$HTTP_PORT"
    else
        log "lighttpd FAILED: $(tail -n3 $LOG | tr '\n' ' ')"
        return 1
    fi
}

stop() {
    running && kill "$(cat $PID)"
    i=0
    while running && [ $i -lt 5 ]; do sleep 1; i=$((i + 1)); done
    running && kill -9 "$(cat $PID)"
    rm -f $PID
}

# start.sh and udhcpc.script call this at the same time during boot
lock() { exec 9> /tmp/https.lock; flock 9; }

case "${1:-}" in
start) lock; start ;;
stop) lock; stop ;;
restart) lock; stop; start ;;
cert)
    lock
    conf
    case "$HTTPS_PORT" in ''|0) exit 0 ;; esac
    cert
    [ $? = 1 ] && running && { stop; start; }
    exit 0 ;;
status)
    conf
    fp=$(sed -n '/BEGIN/,/END/p' $D/cert.pem 2>/dev/null | grep -v -- '-----' | tr -d '\n' | base64 -d 2>/dev/null | sha256sum | cut -c1-64)
    printf '{"running":%s,"port":"%s","san":"%s","sha256":"%s"}\n' "$(running && echo true || echo false)" \
        "$HTTPS_PORT" "$(cat $D/san 2>/dev/null)" "$fp" ;;
*)  echo "usage: $0 start|restart|stop|cert|status" >&2; exit 2 ;;
esac
