#!/tmp/bin/sh
# custom/wifi.sh — Wi-Fi, the backup link (ROADMAP_SD 3.4). Called by start.sh and the HTTP API (/cgi-bin/api/wifi).
#
#   wifi.sh start | restart   by WIFI_* from etc/net.conf (first stops what is running)
#   wifi.sh stop              stop everything, wlan0 down
#   wifi.sh status            state as one line of JSON
#   wifi.sh config            WIFI_* settings as one line of JSON (network passwords are not given out)
#   wifi.sh scan              find networks: JSON array, strong ones first
#   wifi.sh apply <old net.conf>   the API has already written the new net.conf: restart and check; did not connect
#                             within APPLY_WAIT s — restore the old file and restart (state in /tmp/wifi/apply)
#   wifi.sh watch             background loop of backup mode (launched by start)
#
# The module is NOT unloaded here — unlike V851SE, where radio_off did rmmod 8188fu and cut power
# via GPIO139. Reasons: the atbm603x_comb_wifi driver is combined (Wi-Fi+BLE, it is loaded by load_drivers
# from start.local.sh, and on stock boot by run.sh), the power GPIO of this board is unknown, and reloading the
# module can only be tested on a live camera — on failure Wi-Fi would be gone until reboot. So
# radio_on/radio_off bring the interface up and down, and ~0.65 MB of driver memory stays occupied always.
# If savings are ever needed — first check insmod/rmmod by hand, without touching the cable.
#
# The programs are the stock ones, from the card (<CUSTOM>/wifi, placed by custom/tools/get_drivers.sh): wpa_supplicant 2.0 (the only backend is nl80211, checked
# with `-h`), wpa_cli 2.0, hostapd 2.6. DHCP — busybox from the card (udhcpc, udhcpd).
# Stock has no wpa_passphrase or iw: the page computes the PSK from the password (PBKDF2-SHA1), wpa_cli finds networks.
#
# WIFI_MODE: off | sta (client of a network) | ap (own access point). WIFI_BACKUP=1 — turn on only when
# there is no cable link (no link or address on eth0) for longer than WIFI_WAIT s; link and address are back and hold
# 60 s — Wi-Fi turns off. WIFI_BACKUP=0 — Wi-Fi always works, together with eth0.
# The default route via wlan0 has metric 10 (eth0 takes precedence), DNS from wlan0 — only with no address on eth0.
#
# First setup (WIFI_SETUP=1, default): no cable, and a network is not set or does not connect for SETUP_WAIT s —
# the camera brings up its own access point. A phone connects to it, opens the page and enters a network ("Network" tab);
# it did not work — the access point comes back. If a network was set and no one is connected to the point, once every SETUP_TRY s the camera
# tries the network again: the router may simply have been rebooting. WIFI_MODE=off with saved networks — Wi-Fi was turned off
# deliberately, there will be no access point. The password is WIFI_AP_PASS; empty — a random one is created and written to net.conf. Name, password and
# page address are in WIFI-SETUP.txt in the card root.
# The second interface of the same chip is called p2p0 here (V851SE had wlan1, checked: both on phy0):
# we search for networks on it when wlan0 is taken by the access point.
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
# wpa_supplicant, wpa_cli, hostapd: from the card; /usr/app/wifi is the fallback, present only on stock boot.
export PATH=/tmp/bin:$CUSTOM/wifi:/usr/app/wifi:/usr/sbin:/usr/bin:/sbin:/bin
W=/tmp/wifi
IF=wlan0
IF2=p2p0            # second interface of the same radio: scanning while wlan0 is busy
CTL=$W/ctl
UP_HOLD=${UP_HOLD:-60}          # eth0 is fine again for this many seconds — the backup Wi-Fi turns off
APPLY_WAIT=45       # how long we wait for a connection after a settings change
DRV_WAIT=10         # how long we wait for wlan0 after the module is loaded
SETUP_WAIT=${SETUP_WAIT:-120}   # the network does not connect for this many seconds — access point for setup
SETUP_TRY=${SETUP_TRY:-180}     # the access point without clients runs this long, then we try the network again
MOD=atbm603x_comb_wifi      # loaded by load_drivers; we do not unload it (see header)

log() { logger -t wifi "$*"; }
# uptime via builtin read, not cut: the service may be called from the API in an environment without /tmp/bin.
up() { local _u _r; read _u _r < /proc/uptime; echo "${_u%.*}"; }
alive() { local p; p=$(cat "$1" 2>/dev/null) && [ -n "$p" ] && kill -0 "$p" 2>/dev/null; }
if [ -r $CUSTOM/lib/json.sh ]; then . $CUSTOM/lib/json.sh     # js, jsn
else logger -t wifi "no $CUSTOM/lib/json.sh: strings in JSON will be empty"; js() { printf '""'; }; jsn() { echo null; }
fi
hex() { printf '%s' "$1" | hexdump -v -e '/1 "%02x"'; }

conf() {
    WIFI_MODE=off WIFI_BACKUP=1 WIFI_WAIT=30
    WIFI_SSID= WIFI_PSK= WIFI_SSID2= WIFI_PSK2= WIFI_SSID3= WIFI_PSK3=
    WIFI_IPMODE=dhcp WIFI_IP= WIFI_NETMASK=255.255.255.0 WIFI_GATEWAY= WIFI_DNS=
    WIFI_AP_SSID= WIFI_AP_PASS= WIFI_AP_CHANNEL=6 WIFI_AP_IP=192.168.4.1
    WIFI_SETUP=1 HOSTNAME= HTTP_PORT=
    mkdir -p $W
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > $W/conf.$$ && . $W/conf.$$
        rm -f $W/conf.$$
    fi
    case "$WIFI_MODE" in sta|ap) ;; *) WIFI_MODE=off ;; esac
    case "$WIFI_BACKUP" in 0) ;; *) WIFI_BACKUP=1 ;; esac
    case "$WIFI_SETUP" in 0) ;; *) WIFI_SETUP=1 ;; esac
    case "$WIFI_WAIT" in ''|*[!0-9]*) WIFI_WAIT=30 ;; esac
    case "$WIFI_AP_CHANNEL" in [1-9]|1[0-3]) ;; *) WIFI_AP_CHANNEL=6 ;; esac
    [ -n "$WIFI_AP_SSID" ] || WIFI_AP_SSID=${HOSTNAME:-st426}-$(mac | tr -d ':\n' | tail -c 4)
}

# MAC of wlan0. The module is not unloaded here, so the interface always exists; the remembered value
# ($W/mac) remains a fallback — in case the interface does disappear (the driver dropped off USB).
mac() {
    cat /sys/class/net/$IF/address 2>/dev/null || cat $W/mac 2>/dev/null
}

loaded() { grep -q "^$MOD " /proc/modules; }

# ---------- driver ----------
# The module is loaded by load_drivers (start.local.sh), and we do not touch it: drv_on only checks that the radio
# is there, drv_off does nothing (see header).
# The interface appears later than insmod: after reset the chip enumerates on USB and receives firmware (at camera
# boot — about a second and a half after the module), so we wait up to DRV_WAIT s.
drv_on() {
    local i=0
    while [ ! -d /sys/class/net/$IF ] && loaded && [ $i -lt $((DRV_WAIT * 5)) ]; do
        sleep 0.2
        i=$((i + 1))
    done
    [ -d /sys/class/net/$IF ] && { mkdir -p $W; cat /sys/class/net/$IF/address > $W/mac; return 0; }
    if loaded; then
        log "$MOD is loaded but there is no interface $IF"
    else
        log "$MOD is not loaded (no $CUSTOM/wifi/$MOD.ko?); Wi-Fi unavailable"
    fi
    return 1
}

drv_off() { return 0; }     # we do not unload the module

# ---------- eth0: is there a cable link ----------
eth_ok() {      # link and address (DHCP or static — both write /tmp/udhcpc.eth0.ip)
    [ "$(cat /sys/class/net/eth0/carrier 2>/dev/null)" = 1 ] && [ -s /tmp/udhcpc.eth0.ip ]
}

# ---------- client (STA) ----------
net_block() {   # net_block <ssid> <psk|password|empty> <priority>
    [ -n "$1" ] || return 0
    # wpa_supplicant does not accept an SSID longer than 32 bytes and silently exits with code 255 — the whole
    # Wi-Fi setup then does not come up, and WITHOUT diagnostics: the stock build is made
    # with CONFIG_NO_STDOUT_DEBUG=y, nothing gets into the log. Verified on the camera: 32 bytes
    # are accepted, 33 rejected. For Cyrillic that is only 16 letters (UTF-8, 2 bytes per letter),
    # so we skip such a network and say so explicitly, and bring up the others.
    if [ "$(printf '%s' "$1" | wc -c)" -gt 32 ]; then
        log "network '$1' skipped: SSID is longer than 32 bytes ($(printf '%s' "$1" | wc -c)); wpa_supplicant would reject it"
        return 0
    fi
    echo "network={"
    echo "  ssid=$(hex "$1")"
    echo "  scan_ssid=1"                    # finds hidden networks too
    if [ -z "$2" ]; then
        echo "  key_mgmt=NONE"
    elif echo "$2" | grep -qiE '^[0-9a-f]{64}$'; then
        echo "  psk=$2"                     # PSK from the page (PBKDF2), the password is not stored on the camera
    else
        echo "  psk=\"$2\""                 # password entered into net.conf by hand
    fi
    echo "  priority=$3"
    echo "}"
}

sta_start() {
    {
        echo "ctrl_interface=$CTL"
        echo "ap_scan=1"
        echo "update_config=0"
        net_block "$WIFI_SSID" "$WIFI_PSK" 3
        net_block "$WIFI_SSID2" "$WIFI_PSK2" 2
        net_block "$WIFI_SSID3" "$WIFI_PSK3" 1
    } > $W/wpa.conf
    chmod 600 $W/wpa.conf
    ip link set $IF up
    # Without -s (output to syslog): the stock wpa_supplicant 2.0 does NOT accept this switch, although it prints
    # it in usage — with it, it just prints usage and exits, Wi-Fi silently does not come up.
    # Verified on the camera. Our log stays in $W/wpa.log, startup errors go there too.
    if ! wpa_supplicant -B -i $IF -D nl80211 -c $W/wpa.conf -P $W/wpa.pid > $W/wpa.log 2>&1; then
        log "wpa_supplicant FAILED: $(tail -n2 $W/wpa.log | tr '\n' ' ')"
        return 1
    fi
    # Connection events: after a network change — DHCP again (event.sh).
    cat > $W/event.sh <<'EOF'
#!/tmp/bin/sh
# wpa_cli -a: $1 is the interface, $2 is CONNECTED | DISCONNECTED
# PATH is inherited from wifi.sh and has the wpa_cli directory. Without it the SSID is not read: the log said
# "connected to ''", and changing networks did not drop the DHCP lease. Verified on the camera.
case "$2" in
CONNECTED)
    ssid=$(wpa_cli -p /tmp/wifi/ctl -i "$1" status | sed -n 's/^ssid=//p')
    logger -t wifi "$1 connected to '$ssid' ($WPA_ID_STR)"
    p=$(cat /tmp/udhcpc.$1.pid 2>/dev/null) || exit 0
    # Same network: renew the lease; another one: release the address and get a new one.
    [ "$ssid" = "$(cat /tmp/wifi/last_ssid 2>/dev/null)" ] || kill -USR2 "$p" 2>/dev/null
    kill -USR1 "$p" 2>/dev/null
    echo "$ssid" > /tmp/wifi/last_ssid
    ;;
DISCONNECTED) logger -t wifi "$1 disconnected" ;;
esac
EOF
    chmod 755 $W/event.sh
    wpa_cli -p $CTL -i $IF -a $W/event.sh -B -P $W/wpa_cli.pid > /dev/null 2>&1 || log "wpa_cli -a FAILED"

    if [ "$WIFI_IPMODE" = static ]; then
        ip -4 addr flush dev $IF
        ip -4 addr add "$WIFI_IP/$(mask_bits "$WIFI_NETMASK")" broadcast + dev $IF || log "$IF static $WIFI_IP FAILED"
        [ -n "$WIFI_GATEWAY" ] && ip -4 route add default via "$WIFI_GATEWAY" dev $IF metric 10
        if ! eth_ok && [ -n "$WIFI_DNS" ]; then
            for d in $WIFI_DNS; do echo "nameserver $d"; done > /tmp/resolv.conf
        fi
        echo "$WIFI_IP" > /tmp/udhcpc.$IF.ip
    else
        [ -f /tmp/udhcpc.script ] || { tr -d '\r' < $SVC/udhcpc.script > /tmp/udhcpc.script && chmod 755 /tmp/udhcpc.script; }
        udhcpc -f -S -i $IF -s /tmp/udhcpc.script -p /tmp/udhcpc.$IF.pid \
            -t 5 -T 3 -A 10 ${HOSTNAME:+-x hostname:$HOSTNAME} < /dev/null > /dev/null 2>&1 &
    fi
    log "sta on $IF: $(for s in "$WIFI_SSID" "$WIFI_SSID2" "$WIFI_SSID3"; do [ -n "$s" ] && printf "'%s' " "$s"; done)ip $WIFI_IPMODE"
}

mask_bits() {   # 255.255.255.0 → 24
    local n=0 o
    for o in $(echo "$1" | tr . ' '); do
        while [ "$o" -gt 0 ]; do n=$((n + (o & 1))); o=$((o >> 1)); done
    done
    echo $n
}

# ---------- access point (AP) ----------
ap_start() {
    # The same limits as for the client, but hostapd at least writes about them to its log:
    # SSID up to 32 bytes, WPA2 password 8..63 characters. We check ourselves so that the reason is in syslog.
    if [ "$(printf '%s' "$WIFI_AP_SSID" | wc -c)" -gt 32 ]; then
        log "ap: WIFI_AP_SSID is longer than 32 bytes, the access point will not start"
        return 1
    fi
    case "$(printf '%s' "$WIFI_AP_PASS" | wc -c)" in
        8|9|1[0-9]|2[0-9]|3[0-9]|4[0-9]|5[0-9]|6[0-3]) ;;
        *) log "ap: WIFI_AP_PASS must be 8..63 characters (now $(printf '%s' "$WIFI_AP_PASS" | wc -c)), the access point will not start"; return 1 ;;
    esac
    {
        echo "interface=$IF"
        echo "driver=nl80211"
        echo "ctrl_interface=$W/hctl"
        echo "ssid2=$(hex "$WIFI_AP_SSID")"
        echo "utf8_ssid=1"
        echo "hw_mode=g"
        echo "channel=$WIFI_AP_CHANNEL"
        echo "ieee80211n=1"
        echo "wmm_enabled=1"
        echo "auth_algs=1"
        echo "wpa=2"
        echo "wpa_key_mgmt=WPA-PSK"
        echo "rsn_pairwise=CCMP"
        echo "wpa_passphrase=$WIFI_AP_PASS"
    } > $W/hostapd.conf
    chmod 600 $W/hostapd.conf
    ip -4 addr flush dev $IF
    ip link set $IF up
    # -s of hostapd 2.6 was not checked separately, but for consistency with wpa_supplicant we do not use it:
    # the log is written to $W/hostapd.log anyway, and a silent refusal at start costs more than a syslog entry.
    if ! hostapd -B -P $W/hostapd.pid $W/hostapd.conf > $W/hostapd.log 2>&1; then
        log "hostapd FAILED: $(grep -v VLAN $W/hostapd.log | tail -n2 | tr '\n' ' ')"
        return 1
    fi
    ip -4 addr add "$WIFI_AP_IP/24" broadcast + dev $IF
    net=${WIFI_AP_IP%.*}
    cat > $W/udhcpd.conf <<EOF
interface $IF
start $net.100
end $net.199
max_leases 100
lease_file $W/udhcpd.leases
option subnet 255.255.255.0
option router $WIFI_AP_IP
option dns $WIFI_AP_IP
option lease 3600
EOF
    # router and dns are mandatory, although there is no internet or DNS server here. Without them Android considers the network incomplete and
    # opens http://<camera> via mobile internet: the phone is connected but there is no page (seen 2026-12-27).
    touch $W/udhcpd.leases
    # busybox does not write the pidfile from the config (FEATURE_PIDFILE is off): -f in the background and our own pid.
    udhcpd -f -S $W/udhcpd.conf < /dev/null > /dev/null 2>&1 &
    echo $! > $W/udhcpd.pid
    echo "$WIFI_AP_IP" > /tmp/udhcpc.$IF.ip
    log "ap on $IF: '$WIFI_AP_SSID' channel $WIFI_AP_CHANNEL, camera $WIFI_AP_IP"
}

# Connected to the access point: one MAC per line. Stock has no hostapd_cli, but wpa_cli speaks the same protocol.
ap_clients() {
    local m
    m=$(wpa_cli -p $W/hctl -i $IF raw STA-FIRST 2>/dev/null | head -n1)
    while case "$m" in ??:??:??:??:??:??) true ;; *) false ;; esac; do
        echo "$m"
        m=$(wpa_cli -p $W/hctl -i $IF raw "STA-NEXT $m" 2>/dev/null | head -n1)
    done
}

# ---------- access point for first setup ----------
setup_wanted() {
    [ $WIFI_SETUP = 1 ] || return 1
    case $WIFI_MODE in
    sta) return 0 ;;
    off) [ -z "$WIFI_SSID$WIFI_SSID2$WIFI_SSID3" ] ;;
    *) return 1 ;;
    esac
}

setup_url() {       # the page in setup mode opens the "Network" tab itself
    case "${HTTP_PORT:-80}" in
    80) echo "http://$WIFI_AP_IP" ;;
    *)  echo "http://$WIFI_AP_IP:$HTTP_PORT" ;;
    esac
}

setup_creds() {     # access point password, if there is none, and a note in the card root
    local n=$CUSTOM/etc/net.conf f=${CUSTOM%/*}/WIFI-SETUP.txt
    if [ "$(printf '%s' "$WIFI_AP_PASS" | wc -c)" -lt 8 ]; then
        WIFI_AP_PASS=$(tr -dc 'a-hjkmnp-z2-9' < /dev/urandom | head -c 10)
        { [ -f $n ] && tr -d '\r' < $n | grep -v '^WIFI_AP_PASS='; echo "WIFI_AP_PASS='$WIFI_AP_PASS'"; } > $n.new \
            && mv -f $n.new $n && sync || log "setup: access point password not saved to $n"
    fi
    cat > $W/setup.txt <<EOF
Setting up the camera Wi-Fi from a phone

1. Power on the camera without a network cable and wait ${WIFI_WAIT} s, or, if a network was already set, up to $(((WIFI_WAIT + SETUP_WAIT + 59) / 60)) min.
2. Connect the phone to the Wi-Fi network: $WIFI_AP_SSID
   Password: $WIFI_AP_PASS
   If the phone asks whether to stay on a network without internet, answer yes. If it does not ask and the page does
   not open, turn off mobile data for a while.
3. Open $(setup_url) (login admin, same password as for SSH).
4. Find your network, enter its password and press Apply.
EOF
    cmp -s $W/setup.txt $f || { cp $W/setup.txt $f && sync; } || log "setup: cannot write $f"
}

setup_on() {
    radio_off
    drv_on && ap_start || return 1
    touch $W/setup
    echo "ap $(up)" > $W/radio
    log "setup: access point '$WIFI_AP_SSID', page $(setup_url)"
}

# ---------- turn the radio on/off ----------
radio_on() {
    drv_on || return 1
    case "$WIFI_MODE" in
    sta) sta_start ;;
    ap) ap_start ;;
    esac && echo "$WIFI_MODE $(up)" > $W/radio
}

radio_off() {
    local f p
    for f in $W/wpa_cli.pid $W/wpa.pid $W/hostapd.pid $W/udhcpd.pid /tmp/udhcpc.$IF.pid; do
        p=$(cat $f 2>/dev/null) && kill "$p" 2>/dev/null
        rm -f $f
    done
    # The background loop may have been killed in the middle of switching on: the process exists but the pid file does not yet. Such a one would hold wlan0,
    # and the next launch would fail.
    # our busybox has no pkill.
    p=$(pgrep -f "$W/(wpa|hostapd|udhcpd)[.]conf|wpa_cli.*$W/event[.]sh|udhcpc.* -i $IF ") && kill $p 2>/dev/null
    sleep 0.3
    ip -4 addr flush dev $IF 2>/dev/null
    ip link set $IF down 2>/dev/null
    rm -f $W/radio $W/setup $W/last_ssid /tmp/udhcpc.$IF.ip /tmp/udhcpc.$IF.fail
    drv_off
}

sta_ok() {
    [ "$(wcli status | sed -n 's/^wpa_state=//p')" = COMPLETED ] && [ -n "$(wlan_ip)" ]
}

# Background loop: backup mode (Wi-Fi only while there is no cable link) and access point for setup.
watch_loop() {
    local bad=0 good=0 lost=0 t radio since
    echo $$ > $W/watch.pid
    while :; do
        t=$(up) radio= since=
        [ -f $W/radio ] && read radio since < $W/radio
        if eth_ok; then
            bad=0 lost=0
            [ $good = 0 ] && good=$t
            if [ -n "$radio" ] && [ $((t - good)) -ge $UP_HOLD ]; then
                if [ $WIFI_BACKUP = 1 ] || [ $WIFI_MODE = off ]; then
                    log "eth0 is back for ${UP_HOLD} s, backup Wi-Fi off"
                    radio_off
                elif [ -f $W/setup ]; then
                    log "eth0 is back for ${UP_HOLD} s, setup access point off"
                    radio_off
                    radio_on
                fi
            elif [ -z "$radio" ] && [ $WIFI_BACKUP = 0 ] && [ $WIFI_MODE != off ]; then
                radio_on        # failed to turn on — try again
            fi
            echo "eth $good" > $W/watch
        else
            good=0
            [ $bad = 0 ] && bad=$t
            if [ -z "$radio" ]; then
                lost=0
                if [ $((t - bad)) -ge $WIFI_WAIT ]; then
                    if [ $WIFI_MODE = off ] || [ "$WIFI_MODE$WIFI_SSID$WIFI_SSID2$WIFI_SSID3" = sta ]; then
                        setup_wanted && setup_on
                    else
                        log "no link or address on eth0 for ${WIFI_WAIT} s, Wi-Fi $WIFI_MODE on"
                        radio_on
                    fi
                fi
            elif [ -f $W/setup ]; then
                if [ $WIFI_MODE = sta ] && [ -n "$WIFI_SSID$WIFI_SSID2$WIFI_SSID3" ] \
                    && [ $((t - since)) -ge $SETUP_TRY ] && [ -z "$(ap_clients)" ]; then
                    log "setup: nobody is connected to the access point, trying the saved network"
                    radio_off
                    radio_on
                    lost=0
                fi
            elif [ "$radio" = sta ] && setup_wanted; then
                if sta_ok; then lost=0
                elif [ $lost = 0 ]; then lost=$t
                elif [ $((t - lost)) -ge $SETUP_WAIT ]; then
                    log "setup: network has not connected for ${SETUP_WAIT} s"
                    setup_on
                    lost=0
                fi
            fi
            echo "noeth $bad" > $W/watch
        fi
        sleep 5
    done
}

do_stop() {
    local p
    p=$(cat $W/watch.pid 2>/dev/null) && kill "$p" 2>/dev/null
    rm -f $W/watch.pid $W/watch
    radio_off
}

do_start() {
    conf
    do_stop
    # The cable is pulled out, but the eth0 address remains until the lease ends: do not use routes through an interface
    # without a link, otherwise packets to the same subnet would go to eth0. ARP — answer only for one's own interface.
    # wlan0 appears only when the module is loaded and takes the setting from default.
    for c in default eth0 $IF; do
        [ -d /proc/sys/net/ipv4/conf/$c ] && echo 1 > /proc/sys/net/ipv4/conf/$c/ignore_routes_with_linkdown
    done
    echo 1 > /proc/sys/net/ipv4/conf/all/arp_ignore
    echo 2 > /proc/sys/net/ipv4/conf/all/arp_announce
    [ $WIFI_SETUP = 1 ] && setup_creds      # in any mode: the access point name and password may have been changed
    if [ $WIFI_MODE = off ] && ! setup_wanted; then
        log "Wi-Fi off"
        return 0
    fi
    # No module — no radio either. We do not wait for wlan0 itself here: in backup mode it is not needed at once,
    # and in permanent mode drv_on will wait for it.
    if ! loaded; then
        log "module $MOD is not loaded (no $CUSTOM/wifi/$MOD.ko?); Wi-Fi unavailable"
        return 1
    fi
    local rc=0
    if [ $WIFI_MODE != off ] && [ $WIFI_BACKUP = 0 ]; then
        radio_on || rc=1
    fi
    if [ $WIFI_BACKUP = 1 ] || setup_wanted; then
        setsid sh "$SVC/wifi.sh" watch < /dev/null > /dev/null 2>&1 &
    fi
    if [ $WIFI_MODE = off ]; then
        log "Wi-Fi is not configured: without a cable, in ${WIFI_WAIT} s, access point '$WIFI_AP_SSID'"
    elif [ $WIFI_BACKUP = 1 ]; then
        log "Wi-Fi $WIFI_MODE as backup: on after ${WIFI_WAIT} s without eth0"
    fi
    return $rc
}

# ---------- state ----------
wcli() { wpa_cli -p $CTL -i $IF "$@" 2>/dev/null; }
wlan_ip() { ip -4 addr show dev $IF 2>/dev/null | sed -n 's/^ *inet \([0-9.]*\).*/\1/p' | head -n1; }

do_status() {
    local radio since state ssid bssid freq rssi link ip clients watch wt apply
    conf
    read radio since 2>/dev/null < $W/radio
    state= ssid= bssid= freq= rssi= link= clients=null
    if [ "$radio" = sta ] && alive $W/wpa.pid; then
        wcli status > $W/st.$$
        state=$(sed -n 's/^wpa_state=//p' $W/st.$$)
        ssid=$(sed -n 's/^ssid=//p' $W/st.$$)
        bssid=$(sed -n 's/^bssid=//p' $W/st.$$)
        freq=$(sed -n 's/^freq=//p' $W/st.$$)
        # The stock wpa_cli 2.0 does NOT report the frequency in status (checked), but it and the link speed
        # come from signal_poll: RSSI, LINKSPEED (Mbit/s), FREQUENCY (MHz). We take them from there.
        if [ "$state" = COMPLETED ]; then
            wcli signal_poll > $W/sp.$$
            rssi=$(sed -n 's/^RSSI=//p' $W/sp.$$)
            [ -n "$freq" ] || freq=$(sed -n 's/^FREQUENCY=//p' $W/sp.$$)
            link=$(sed -n 's/^LINKSPEED=//p' $W/sp.$$)
            rm -f $W/sp.$$
        fi
        rm -f $W/st.$$
    elif [ "$radio" = ap ]; then
        alive $W/hostapd.pid && state=AP || state=FAILED
        ssid=$WIFI_AP_SSID
        clients=$(ap_clients | wc -l)
    fi
    ip=$(wlan_ip)
    read watch wt 2>/dev/null < $W/watch
    apply=null
    [ -f $W/apply ] && apply=$(cat $W/apply)
    printf '{"mode":"%s","backup":%s,"wait":%s,"present":%s,"loaded":%s,"radio":%s,"since":%s,"eth_ok":%s,"eth_down_for":%s,"state":%s,"ssid":%s,"bssid":%s,"freq":%s,"rssi":%s,"linkspeed":%s,"ip":%s,"mac":%s,"clients":%s,"setup":%s,"apply":%s}\n' \
        $WIFI_MODE $([ $WIFI_BACKUP = 1 ] && echo true || echo false) $WIFI_WAIT \
        $([ -d /sys/class/net/$IF ] && echo true || echo false) $(loaded && echo true || echo false) \
        "$([ -n "$radio" ] && js "$radio" || echo null)" "$([ -n "$since" ] && echo $(($(up) - since)) || echo null)" \
        $(eth_ok && echo true || echo false) "$([ "$watch" = noeth ] && echo $(($(up) - wt)) || echo null)" \
        "$([ -n "$state" ] && js "$state" || echo null)" "$(js "$ssid")" "$(js "$bssid")" "${freq:-null}" "${rssi:-null}" "${link:-null}" \
        "$([ -n "$ip" ] && js "$ip" || echo null)" "$(js "$(mac)")" "$clients" $([ -f $W/setup ] && echo true || echo false) "$apply"
}

do_config() {
    conf
    printf '{"mode":"%s","backup":%s,"wait":%s,"networks":[' $WIFI_MODE $([ $WIFI_BACKUP = 1 ] && echo true || echo false) $WIFI_WAIT
    sep=
    for i in 1 2 3; do
        [ $i = 1 ] && n= || n=$i
        eval "s=\$WIFI_SSID$n p=\$WIFI_PSK$n"
        [ -n "$s" ] || continue
        printf '%s{"ssid":%s,"open":%s}' "$sep" "$(js "$s")" $([ -z "$p" ] && echo true || echo false)
        sep=,
    done
    printf '],"ipmode":"%s","ip":%s,"netmask":%s,"gateway":%s,"dns":%s,"ap_ssid":%s,"ap_pass":%s,"ap_channel":%s,"ap_ip":%s}\n' \
        "$WIFI_IPMODE" "$(js "$WIFI_IP")" "$(js "$WIFI_NETMASK")" "$(js "$WIFI_GATEWAY")" "$(js "$WIFI_DNS")" \
        "$(js "$WIFI_AP_SSID")" "$(js "$WIFI_AP_PASS")" "$WIFI_AP_CHANNEL" "$(js "$WIFI_AP_IP")"
}

# Network search. If wpa_supplicant is already running on wlan0 — via it, otherwise a temporary one on p2p0
# (wlan0 may be taken by the access point); p2p0 is the same phy0, checked.
do_scan() {
    local ctl=$CTL ifc=$IF tmp= i
    read radio since 2>/dev/null < $W/radio
    mkdir -p $W
    if [ "$radio" != sta ] || ! alive $W/wpa.pid; then
        drv_on || { echo '{"error":"no Wi-Fi module"}'; return 1; }
        ifc=$IF2 ctl=$W/sctl tmp=1
        [ -d /sys/class/net/$ifc ] || ifc=$IF
        printf 'ctrl_interface=%s\nap_scan=1\nupdate_config=0\n' $ctl > $W/scan.conf
        ip link set $ifc up
        wpa_supplicant -B -i $ifc -D nl80211 -c $W/scan.conf -P $W/scan.pid > /dev/null 2>&1 || { echo '{"error":"wpa_supplicant failed"}'; return 1; }
        sleep 1
    fi
    wpa_cli -p $ctl -i $ifc scan > /dev/null 2>&1
    # Results arrive in 3–6 s: we read no earlier than 5 s and no later than 8 s.
    i=0
    while [ $i -lt 16 ]; do
        sleep 0.5
        i=$((i + 1))
        [ $i -ge 10 ] && [ "$(wpa_cli -p $ctl -i $ifc scan_results 2>/dev/null | wc -l)" -gt 1 ] && break
    done
    wpa_cli -p $ctl -i $ifc scan_results 2>/dev/null > $W/scan.txt
    if [ -n "$tmp" ]; then
        kill "$(cat $W/scan.pid)" 2>/dev/null
        rm -f $W/scan.pid
        sleep 0.3
        [ "$ifc" != $IF ] || [ -z "$radio" ] && ip link set $ifc down
        [ -z "$radio" ] && drv_off      # the radio was off — the module was needed only for the search
    fi
    # bssid freq signal flags ssid; wpa_cli gives an SSID with non-ASCII bytes as \xNN — the page decodes it.
    awk -F'\t' 'NR > 1 && $5 != "" {
            s = $5; gsub(/\\/, "\\\\", s); gsub(/"/, "\\\"", s)
            if (!(s in best) || $3 + 0 > best[s]) { best[s] = $3 + 0; fr[s] = $2; fl[s] = $4 }
        }
        END {
            n = 0
            for (s in best) { n++; k[n] = s }
            for (i = 1; i <= n; i++) for (j = i + 1; j <= n; j++) if (best[k[j]] > best[k[i]]) { t = k[i]; k[i] = k[j]; k[j] = t }
            printf "["
            for (i = 1; i <= n; i++) {
                s = k[i]; f = fl[s]
                sec = f ~ /SAE/ ? "WPA3" : f ~ /EAP/ ? "EAP" : f ~ /WPA2/ ? "WPA2" : f ~ /WPA/ ? "WPA" : f ~ /WEP/ ? "WEP" : "open"
                printf "%s{\"ssid\":\"%s\",\"signal\":%d,\"freq\":%d,\"security\":\"%s\"}", (i > 1 ? "," : ""), s, best[s], fr[s], sec
            }
            print "]"
        }' $W/scan.txt
}

# Apply with rollback: the new net.conf is already on the card, $1 is the old one.
do_apply() {
    local old=$1 i radio since state ip why key=0 setup=0
    [ -f $W/setup ] && setup=1
    echo "{\"state\":\"pending\",\"at\":$(up)}" > $W/apply
    sleep 1                                     # let the CGI send the response before Wi-Fi goes away
    do_start
    # No cable — turn on and check at once, without waiting for WIFI_WAIT.
    [ $WIFI_MODE != off ] && [ ! -f $W/radio ] && ! eth_ok && radio_on
    radio=
    read radio since 2>/dev/null < $W/radio
    why=
    case "$radio" in
    sta)
        i=0
        while [ $i -lt $APPLY_WAIT ]; do
            sleep 1
            i=$((i + 1))
            state=$(wcli status | sed -n 's/^wpa_state=//p')
            ip=$(wlan_ip)
            [ "$state" = COMPLETED ] && [ -n "$ip" ] && break
            # Wrong password: it got as far as the key exchange, and wpa_supplicant temporarily disabled the network. It does not
            # write about this to its log (build without debugging). There is one network — no point waiting further.
            [ "$state" = 4WAY_HANDSHAKE ] && key=1
            if [ $key = 1 ] && wcli list_networks | grep -q 'TEMP-DISABLED'; then
                key=2
                [ -z "$WIFI_SSID2$WIFI_SSID3" ] && break
            fi
        done
        if [ "$state" != COMPLETED ]; then
            why="not connected in $APPLY_WAIT s (state ${state:-none})"
            [ $key = 2 ] && why="wrong password"
        elif [ -z "$ip" ]; then
            why="connected, but no address from DHCP in $APPLY_WAIT s"
        fi
        ;;
    '') [ $WIFI_MODE = off ] || eth_ok || why="Wi-Fi did not start, see syslog (tag wifi)" ;;
    ap)
        sleep 2
        alive $W/hostapd.pid || why="hostapd failed: $(grep -v VLAN $W/hostapd.log | tail -n1)"
        ;;
    esac
    if [ -z "$why" ]; then
        # No network was set at all (e.g. the access point password was changed) — bring up the point at once, with the new settings.
        [ $setup = 1 ] && [ $WIFI_MODE = off ] && setup_wanted && ! eth_ok && setup_on
        echo "{\"state\":\"ok\",\"at\":$(up)}" > $W/apply
        log "new settings applied (${radio:-radio off})"
        return 0
    fi
    log "new settings failed: $why; rolling back"
    if [ -f "$old" ]; then
        cp "$old" $CUSTOM/etc/net.conf.new && mv -f $CUSTOM/etc/net.conf.new $CUSTOM/etc/net.conf && sync
        do_start
    fi
    # Setup was via the access point — bring it back at once, so that the phone sees the reason for the failure.
    [ $setup = 1 ] && ! eth_ok && setup_on
    echo "{\"state\":\"rollback\",\"at\":$(up),\"error\":$(js "$why")}" > $W/apply
}

case "$1" in
start|restart) do_start ;;
stop)   do_stop ;;
status) do_status ;;
config) do_config ;;
scan)   do_scan ;;
apply)  do_apply "$2" ;;
watch)  conf; watch_loop ;;
*)  echo "usage: $0 start|restart|stop|status|config|scan|apply <old net.conf>" >&2; exit 2 ;;
esac
