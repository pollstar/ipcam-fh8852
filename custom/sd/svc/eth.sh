#!/tmp/bin/sh
# custom/eth.sh — wired network eth0 (ROADMAP_SD 3.2, 3.3, 5.26). Called by start.sh and the HTTP API (/cgi-bin/api/eth).
#
#   eth.sh start | restart    by MAC, MODE, HOSTNAME, MTU, IP, NETMASK, GATEWAY, DNS from etc/net.conf
#   eth.sh stop               stop udhcpc, remove the address
#   eth.sh status             state as one line of JSON
#   eth.sh config             settings as one line of JSON
#   eth.sh apply <old net.conf>   the API has already written the new net.conf: restart and wait for confirmation
#                             for CONFIRM_WAIT s (eth.sh confirm — sent by a page that sees the camera again);
#                             no confirmation — restore the old file and restart (state in /tmp/eth/apply)
#   eth.sh confirm
#
# The kernel gives eth0 a random MAC on every boot, so the MAC is set explicitly, otherwise the router
# would see a new device each time and hand out a new address.
# Source on ST426 (differs from V851SE): first the MAC from etc/net.conf, otherwise the factory one from
# the stock config/mac.conf (line "mac=AA:BB:..."), the jffs2 partition is mounted at /tmp/etc/config.
# `fw_printenv ethaddr` does NOT work here: on this board the MAC is not in the U-Boot env, and there is no
# fw_printenv utility on the card — so the common fallback to it is replaced by reading mac.conf.
#
# DHCP — busybox udhcpc with svc/udhcpc.script, in the background: start does not wait for an address, without a cable udhcpc
# repeats requests itself. The stock run.sh starts its udhcpc with -q (got an address and exited),
# that is, nobody renews the lease; our udhcpc stays in the background and renews it itself.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM is not hard-coded: every board has its own (V851SE: /media/custom, ST426: /mnt/sdcard/custom).
# Taken from the environment (start.sh exports it), otherwise from the script path: svc/ is inside CUSTOM.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
SVC=$CUSTOM/svc
E=/tmp/eth
IF=eth0
CONFIRM_WAIT=90

log() {     # to syslog, to the UART and to stdout (from start.sh — to /tmp/custom.log)
    # uptime via builtin read, not cut: the stock busybox of ST426 has no cut, tr or head
    # (checked on a live camera), and the service may be called from the API before our busybox is installed.
    local _up _r m
    read _up _r < /proc/uptime 2>/dev/null
    m="[eth $_up] $*"
    logger -t eth "$*"
    echo "$m" > /dev/console
    echo "$m"
}
up() { local _u _r; read _u _r < /proc/uptime; echo "${_u%.*}"; }
if [ -r $CUSTOM/lib/json.sh ]; then . $CUSTOM/lib/json.sh     # js, jsn
else logger -t eth "no $CUSTOM/lib/json.sh: strings in JSON will be empty"; js() { printf '""'; }; jsn() { echo null; }
fi

# Factory MAC from the stock config/mac.conf (format "mac=XX:XX:..."). The file is not read via
# ". $f": it is a vendor config, there is no reason to execute it with the shell.
mac_factory() {
    local f line
    for f in /tmp/etc/config/mac.conf /etc/config/mac.conf; do
        [ -f "$f" ] || continue
        while IFS= read -r line || [ -n "$line" ]; do
            case "$line" in
                mac=*) echo "${line#mac=}" | tr -d '\r'; return 0 ;;
            esac
        done < "$f"
    done
    return 1
}

conf() {
    MAC= MODE=dhcp HOSTNAME= MTU=1500 IP= NETMASK=255.255.255.0 GATEWAY= DNS=
    mkdir -p $E
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > $E/conf.$$ && . $E/conf.$$
        rm -f $E/conf.$$
    fi
    [ "$MODE" = static ] || MODE=dhcp
}

mask_bits() {   # 255.255.255.0 → 24
    local n=0 o
    for o in $(echo "$1" | tr . ' '); do
        while [ "$o" -gt 0 ]; do n=$((n + (o & 1))); o=$((o >> 1)); done
    done
    echo $n
}

do_stop() {
    local p
    p=$(cat /tmp/udhcpc.$IF.pid 2>/dev/null) && kill "$p" 2>/dev/null
    rm -f /tmp/udhcpc.$IF.pid /tmp/udhcpc.$IF.ip /tmp/udhcpc.$IF.fail /tmp/udhcpc.$IF.info
    ip -4 route flush dev $IF 2>/dev/null
    ip -4 addr flush dev $IF 2>/dev/null
}

do_start() {
    local mac cur
    conf
    do_stop
    cur=$(hostname)
    [ -n "$HOSTNAME" ] && hostname "$HOSTNAME"
    # 3.5 the name changed ("Network" tab) — mDNS announces the new one; mdnsd tracks addresses itself
    [ "$(hostname)" != "$cur" ] && [ -f $SVC/mdns.sh ] && pidof mdnsd > /dev/null && sh $SVC/mdns.sh restart < /dev/null > /dev/null 2>&1
    # 5.38 and ONVIF: camera name goes into the scope (that is how clients show it in the list of discovered ones)
    [ "$(hostname)" != "$cur" ] && [ -f $SVC/onvif.sh ] && [ -f /tmp/onvif/wsd.pid ] && sh $SVC/onvif.sh restart < /dev/null > /dev/null 2>&1
    mac=$MAC
    [ -n "$mac" ] || mac=$(mac_factory)
    cur=$(cat /sys/class/net/$IF/address)
    # The driver usually accepts MAC and MTU only on a downed interface (MTU on an up one — EBUSY);
    # the link then takes 2–3 s to come up, so we bring it down only if something changes.
    if ! echo "$mac" | grep -qiE '^([0-9a-f]{2}:){5}[0-9a-f]{2}$'; then
        log "$IF: нет годного MAC в net.conf и config/mac.conf ('$mac'), оставляю случайный $cur"
        mac=$cur
    fi
    mac=$(echo "$mac" | tr A-F a-f)
    if [ "$mac" != "$cur" ] || { [ -n "$MTU" ] && [ "$MTU" != "$(cat /sys/class/net/$IF/mtu)" ]; }; then
        ip link set $IF down
        [ "$mac" != "$cur" ] && { ip link set $IF address "$mac" || log "$IF: set MAC $mac FAILED"; }
        [ -n "$MTU" ] && { ip link set $IF mtu "$MTU" || log "$IF: set mtu $MTU FAILED"; }   # the stock run.sh sets 1200
    fi
    ip link set $IF up
    log "$IF: MAC $(cat /sys/class/net/$IF/address), mtu $(cat /sys/class/net/$IF/mtu), mode $MODE"

    if [ "$MODE" = static ]; then
        ip -4 addr add "$IP/$(mask_bits "$NETMASK")" broadcast + dev $IF || { log "$IF: static $IP FAILED"; return 1; }
        [ -n "$GATEWAY" ] && ip -4 route add default via "$GATEWAY" dev $IF
        for d in $DNS; do echo "nameserver $d"; done > /tmp/resolv.conf
        echo "$IP" > /tmp/udhcpc.$IF.ip
        log "$IF: static $IP/$NETMASK gw ${GATEWAY:--}"
        return 0
    fi
    # 3.3 DHCP: udhcpc in foreground (-f) but in the background (&). Without -n it does not exit on failure: 5 attempts 3 s apart,
    # a 10 s pause and again. Messages go to syslog (-S): without a cable udhcpc writes every 3 s.
    tr -d '\r' < $SVC/udhcpc.script > /tmp/udhcpc.script && chmod 755 /tmp/udhcpc.script
    udhcpc -f -S -i $IF -s /tmp/udhcpc.script -p /tmp/udhcpc.$IF.pid \
        -t 5 -T 3 -A 10 ${HOSTNAME:+-x hostname:$HOSTNAME} < /dev/null > /dev/null 2>&1 &
    log "$IF: udhcpc started in background, log in syslog"
}

do_status() {
    local ip carrier gw lease at server apply
    conf
    carrier=$(cat /sys/class/net/$IF/carrier 2>/dev/null)
    ip=$(ip -4 addr show dev $IF 2>/dev/null | sed -n 's/^ *inet \([0-9.]*\/[0-9]*\).*/\1/p' | head -n1)
    gw=$(ip -4 route show default dev $IF 2>/dev/null | awk '{ print $3; exit }')
    # udhcpc.script writes bound/renew: "<server> <lease, s> <uptime of receipt>"
    read server lease at 2>/dev/null < /tmp/udhcpc.$IF.info
    apply=null
    [ -f $E/apply ] && apply=$(cat $E/apply)
    printf '{"link":%s,"speed":%s,"duplex":%s,"mac":%s,"mtu":%s,"mode":"%s","ip":%s,"gateway":%s,"dns":%s,"hostname":%s,"dhcp_server":%s,"lease":%s,"lease_ago":%s,"apply":%s,"mdns":%s}\n' \
        $([ "$carrier" = 1 ] && echo true || echo false) \
        "$([ "$carrier" = 1 ] && cat /sys/class/net/$IF/speed 2>/dev/null || echo null)" \
        "$([ "$carrier" = 1 ] && jsn "$(cat /sys/class/net/$IF/duplex 2>/dev/null)" || echo null)" \
        "$(js "$(cat /sys/class/net/$IF/address)")" "$(cat /sys/class/net/$IF/mtu)" $MODE "$(jsn "$ip")" "$(jsn "$gw")" \
        "$(js "$(sed -n 's/^nameserver //p' /tmp/resolv.conf 2>/dev/null | tr '\n' ' ' | sed 's/ $//')")" "$(js "$(hostname)")" \
        "$(jsn "$server")" "${lease:-null}" "$([ -n "$at" ] && echo $(($(up) - at)) || echo null)" "$apply" \
        "$(sh $SVC/mdns.sh status 2>/dev/null || echo null)"
}

do_config() {
    conf
    printf '{"mode":"%s","ip":%s,"netmask":%s,"gateway":%s,"dns":%s,"hostname":%s,"mtu":%s,"mac":%s,"mac_default":%s}\n' \
        $MODE "$(js "$IP")" "$(js "$NETMASK")" "$(js "$GATEWAY")" "$(js "$DNS")" "$(js "$HOSTNAME")" "$(js "$MTU")" \
        "$(js "$MAC")" "$(js "$(mac_factory)")"
}

# Apply with rollback (5.26): the new net.conf is already on the card, $1 is the old one.
do_apply() {
    local old=$1 i
    rm -f $E/confirmed
    echo "{\"state\":\"pending\",\"at\":$(up),\"wait\":$CONFIRM_WAIT}" > $E/apply
    sleep 1                                     # let the CGI send the response before the address changes
    do_start
    log "new settings applied, waiting ${CONFIRM_WAIT} s for confirmation from the page"
    i=0
    while [ $i -lt $CONFIRM_WAIT ]; do
        sleep 1
        i=$((i + 1))
        if [ -f $E/confirmed ]; then
            echo "{\"state\":\"ok\",\"at\":$(up)}" > $E/apply
            log "new settings confirmed"
            return 0
        fi
    done
    log "no confirmation in ${CONFIRM_WAIT} s, rolling back"
    if [ -f "$old" ]; then
        cp "$old" $CUSTOM/etc/net.conf.new && mv -f $CUSTOM/etc/net.conf.new $CUSTOM/etc/net.conf && sync
        do_start
    fi
    echo "{\"state\":\"rollback\",\"at\":$(up),\"error\":\"not confirmed in $CONFIRM_WAIT s\"}" > $E/apply
}

case "$1" in
start|restart) do_start ;;
stop)    do_stop ;;
status)  do_status ;;
config)  do_config ;;
apply)   do_apply "$2" ;;
confirm) mkdir -p $E; touch $E/confirmed ;;
*)  echo "usage: $0 start|restart|stop|status|config|apply <old net.conf>|confirm" >&2; exit 2 ;;
esac
