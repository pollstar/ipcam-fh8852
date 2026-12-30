#!/tmp/bin/sh
# svc/onvif.sh — ONVIF (ROADMAP 3.3): NVRs, Home Assistant, Frigate and ONVIF Device Manager find and connect the
# camera. Called by start.sh and the HTTP API.
#
#   onvif.sh start | restart   by ONVIF* and HOSTNAME from etc/net.conf, stream and PTZ from app/vrec.conf
#   onvif.sh stop
#   onvif.sh conf              rebuild /tmp/onvif/onvif.conf after a change of video settings; services keep running
#   onvif.sh status            state as one line of JSON
#
# The server is onvif_simple_server (roleoroleo, GPLv3), built by custom/tools/build_onvif.sh, three programs in custom/bin:
#   onvif_simple_server  CGI for the services device, media, media2, ptz, events, deviceio, imaging: one program under
#                        different names, lives for one request. Response templates — custom/onvif/*_files/*.xml.
#   wsd_simple_server    WS-Discovery daemon (UDP 3702, multicast 239.255.255.250): the camera is found through it.
#                        Kept running by onvif.sh watch on eth0, or on wlan0 when there is no cable.
#   onvif_notify_server  event daemon: watches /tmp/onvif/events (inotify) and tells the subscribers when vrec
#                        (zones.c) creates and removes the files motion and person there. With ONVIF_EVENTS=1.
# Services: http://<ip>:<ONVIF_PORT>/onvif/device_service, a second busybox httpd (patch
# custom/tools/busybox-patches/0001): the main one keeps its whole root under Basic auth, while ONVIF clients send
# SOAP without it. Its root is /tmp/onvif-www: FAT has no links, and the CGI tells services apart by its own name.
# Snapshot: http://<ip>:<ONVIF_PORT>/cgi-bin/snap?src=main, MJPEG: .../cgi-bin/mjpeg?src=main.
#
# Password: ONVIF_USER and ONVIF_PASS in net.conf in plain text, UsernameToken cannot be checked against
# /etc/shadow. Empty ONVIF_PASS — no check: stream address, PTZ and reboot are open to the whole network.
# RTSP has its own login, rtsp_auth in vrec.conf. Clients usually use one login for both: set the same.
# Clients compare clocks: with a wrong camera clock a login with a password may fail.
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
TPL=$CUSTOM/onvif
D=/tmp/onvif
WWW=/tmp/onvif-www
CONF=$D/onvif.conf
SERVICES="device media media2 ptz events deviceio imaging"
MODEL=FH8852V201

log() { logger -t onvif "$*"; }
if [ -r $CUSTOM/lib/json.sh ]; then . $CUSTOM/lib/json.sh     # js, jsn
else logger -t onvif "no $CUSTOM/lib/json.sh: strings in JSON will be empty"; js() { printf '""'; }; jsn() { echo null; }
fi

conf() {
    ONVIF=1 ONVIF_PORT=8899 ONVIF_USER=admin ONVIF_PASS= ONVIF_EVENTS=1 HOSTNAME= TZ=UTC0
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > /tmp/onvif.conf.$$ && . /tmp/onvif.conf.$$
        rm -f /tmp/onvif.conf.$$
    fi
    [ -n "$HOSTNAME" ] || HOSTNAME=$(hostname)
    case "$ONVIF_PORT" in ''|*[!0-9]*) ONVIF_PORT=8899 ;; esac
}

# A key of vrec.conf (a number or a simple word) or the vrec default (src/plat/defaults.c): vc <key> <default>
vc() {
    v=$(tr -d '\r' < $CUSTOM/app/vrec.conf 2>/dev/null | sed -n "s/^$1=\([A-Za-z0-9_.\/-]*\)\$/\1/p" | tail -n1)
    echo "${v:-$2}"
}

http_pid() { [ -f $D/httpd.pid ] && kill -0 "$(cat $D/httpd.pid)" 2>/dev/null && cat $D/httpd.pid; }
wsd_pid()  { [ -f $D/wsd.pid ] && kill -0 "$(cat $D/wsd.pid)" 2>/dev/null && cat $D/wsd.pid; }
ntf_pid()  { [ -f $D/notify.pid ] && kill -0 "$(cat $D/notify.pid)" 2>/dev/null && cat $D/notify.pid; }

rtsp_url() {    # rtsp_url <path>: the server puts its own address in place of %s
    [ "$RTSP_PORT" = 554 ] && echo "rtsp://%s/$1" || echo "rtsp://%s:$RTSP_PORT/$1"
}

profile() {     # profile <name> <width> <height> <rtsp path> <fps> <kbit/s>
    cat <<EOT

name=$1
width=$2
height=$3
url=$(rtsp_url "$4")
snapurl=http://%s:$ONVIF_PORT/cgi-bin/snap?src=$1
type=H264
bitrate=$6
framerate=$5
audio_encoder=$AENC
audio_decoder=NONE
EOT
}

# The server dictates the order of lines in onvif.conf: general, profiles, PTZ, events.
write_conf() {
    RTSP_PORT=$(vc rtsp_port 554)
    grep -q "^APP=.*vrec" $CUSTOM/app/app.conf 2>/dev/null || RTSP_PORT=0
    AENC=NONE
    if [ "$(vc audio_live 1)" = 1 ]; then
        case "$(vc audio off)" in aac) AENC=AAC ;; g711a) AENC=G711 ;; esac
    fi
    mac=$(cat /sys/class/net/eth0/address 2>/dev/null | tr -d ':' | tr a-f A-F)
    ptz=$(vc ptz 1)
    mkdir -p $D
    {
        cat <<EOT
model=$MODEL
manufacturer=ipcam-fh8852
firmware_ver=$(date -r $CUSTOM/app/vrec +%Y%m%d 2>/dev/null || echo custom)
hardware_id=$MODEL
serial_num=${mac:-000000000000}
port=$ONVIF_PORT
scope=onvif://www.onvif.org/Profile/Streaming
scope=onvif://www.onvif.org/type/video_encoder
$([ $AENC != NONE ] && echo scope=onvif://www.onvif.org/type/audio_encoder)
$([ "$ptz" = 1 ] && echo scope=onvif://www.onvif.org/type/ptz)
scope=onvif://www.onvif.org/hardware/$MODEL
scope=onvif://www.onvif.org/name/$HOSTNAME
$([ -n "$ONVIF_PASS" ] && printf 'user=%s\npassword=%s' "$ONVIF_USER" "$ONVIF_PASS")
adv_enable_media2=0
adv_enable_imaging=0
adv_fault_if_unknown=0
adv_fault_if_set=0
adv_synology_nvr=0
EOT
        if [ "$RTSP_PORT" != 0 ]; then
            profile main "$(vc width 1920)" "$(vc height 1080)" "$(vc rtsp_path stream)" "$(vc fps 25)" "$(vc bitrate 0)"
        fi
        # PTZ: commands go through app/onvif-ptz.sh, it calls the same HTTP API as the page.
        # Coordinates are degrees from the end stop (as POST api/ptz?pan=&tilt=). No zoom on this camera.
        P="/tmp/bin/sh $CUSTOM/app/onvif-ptz.sh"
        if [ "$ptz" = 1 ] && [ "$RTSP_PORT" != 0 ]; then
            cat <<EOT

ptz=1
zoom=0
min_step_x=0
max_step_x=$(vc ptz_pan_deg 350)
min_step_y=0
max_step_y=$(vc ptz_tilt_deg 92)
min_step_z=0
max_step_z=0
get_position=$P position
is_moving=$P moving
move_left=$P move left
move_right=$P move right
move_up=$P move up
move_down=$P move down
move_stop=$P stop %s
move_preset=$P goto %d
goto_home_position=$P home
set_preset=$P save %d %s
remove_preset=$P del %d
jump_to_abs=$P abs %f,%f,%f
jump_to_rel=$P rel %f,%f,%f
get_presets=$P presets
EOT
        else
            printf '\nptz=0\n'
        fi
        # Events (zones): the topics Home Assistant and Frigate understand; 3 — PullPoint and subscription.
        if [ "$ONVIF_EVENTS" = 1 ] && [ "$RTSP_PORT" != 0 ]; then
            cat <<EOT

events=3
topic=tns1:VideoSource/MotionAlarm
source_name=Source
source_type=tt:ReferenceToken
source_value=VideoSourceToken
input_file=$D/events/motion
topic=tns1:RuleEngine/MyRuleDetector/PeopleDetect
source_name=VideoSourceConfigurationToken
source_type=xsd:string
source_value=VideoSourceToken
input_file=$D/events/person
EOT
        fi
    } | grep -v '^$' > $CONF.new
    chmod 600 $CONF.new         # the password is inside
    mv -f $CONF.new $CONF
}

www() {     # root of the second httpd: services are links to one binary, templates are links to directories on the card
    rm -rf $WWW
    mkdir -p $WWW/onvif
    for s in $SERVICES; do ln -s $BIN/onvif_simple_server $WWW/onvif/${s}_service; done
    for d in $TPL/*_files; do ln -s "$d" $WWW/onvif/; done
    # snapshot and MJPEG: the same cgi-bin/api of the page, under these names it serves nothing else
    mkdir -p $WWW/cgi-bin
    for s in snap mjpeg; do ln -s $CUSTOM/app/www/cgi-bin/api $WWW/cgi-bin/$s; done
}

# net_now → $net: "<interface> <address>" WS-Discovery must work on, empty — no network. eth0 first, as for the default
# route. eth.sh, wifi.sh and udhcpc.script write the address to /tmp/udhcpc.<interface>.ip in every mode.
# Builtins only: called every 5 s.
net_now() {
    net=
    for n in eth0 wlan0; do
        c= a=
        read -r c 2>/dev/null < /sys/class/net/$n/carrier
        [ "$c" = 1 ] && [ -s /tmp/udhcpc.$n.ip ] && read -r a < /tmp/udhcpc.$n.ip
        [ -z "$a" ] || { net="$n $a"; return; }
    done
}

# wsd_simple_server joins the multicast group on one address, at its start, and exits if there is none. So it is started
# when the network appears and restarted when the address or the interface changes (cable ↔ Wi-Fi), or if it died.
do_watch() {
    conf
    scopes=$(sed -n 's/^scope=//p' $CONF | tr '\n' ' ' | sed 's/ $//')      # as in GetScopes
    cur=
    while :; do
        net_now
        if [ -n "$net" ] && { [ "$net" != "$cur" ] || ! wsd_pid > /dev/null; }; then
            killall wsd_simple_server 2>/dev/null && sleep 1
            # goes to the background itself
            $BIN/wsd_simple_server -i "${net% *}" -x "http://%s:$ONVIF_PORT/onvif/device_service" -m $MODEL \
                -n ipcam-fh8852 -s "$scopes" -p $D/wsd.pid -t $TPL/wsd_files
            sleep 1
            if wsd_pid > /dev/null; then log "WS-Discovery on $net"
            elif [ "$net" != "$cur" ]; then log "wsd_simple_server FAILED on $net: $(tail -n2 $D/wsd.log 2>/dev/null | tr '\n' ' ')"
            fi
            cur=$net
        fi
        sleep 5
    done
}

do_stop() {
    p=$(cat $D/watch.pid 2>/dev/null) && kill "$p" 2>/dev/null       # first: it would start wsd again
    p=$(wsd_pid) && kill "$p" 2>/dev/null       # wsd sends Bye and exits
    p=$(http_pid) && kill "$p" 2>/dev/null
    p=$(ntf_pid) && kill "$p" 2>/dev/null
    i=0
    while { wsd_pid > /dev/null || http_pid > /dev/null || ntf_pid > /dev/null; } && [ $i -lt 5 ]; do sleep 1; i=$((i + 1)); done
    p=$(wsd_pid) && kill -9 "$p" 2>/dev/null
    p=$(http_pid) && kill -9 "$p" 2>/dev/null
    p=$(ntf_pid) && kill -9 "$p" 2>/dev/null
    killall wsd_simple_server 2>/dev/null       # the watcher could have been starting it
    rm -f $D/httpd.pid $D/wsd.pid $D/notify.pid $D/watch.pid
}

do_start() {
    conf
    do_stop
    if [ "$ONVIF" != 1 ]; then
        log "off (ONVIF=$ONVIF in net.conf)"
        return 0
    fi
    [ -x $BIN/onvif_simple_server ] && [ -x $BIN/wsd_simple_server ] && [ -d $TPL/device_service_files ] ||
        { log "no onvif_simple_server in $BIN or templates in $TPL"; return 1; }
    mkdir -p $D/events                          # vrec creates and removes files here; do not clean: an event may be in progress
    mkdir -p /dev/shm                           # shm_open of the event service; /dev is our own tmpfs without it
    write_conf
    www
    # The environment of the daemons. CUSTOM: cgi-bin/api started through a link cannot find the root by its own path.
    # REQUEST_METHOD is left over when the HTTP API runs this script: onvif_notify_server would take itself for a CGI.
    export CUSTOM
    unset REQUEST_METHOD REMOTE_ADDR
    export TZ                                   # inherited by CGI: local time in GetSystemDateAndTime
    # The ONVIF services check the password themselves (UsernameToken in SOAP), for the snapshot and MJPEG httpd
    # does it: Basic auth with the same password.
    : > $D/httpd.conf
    chmod 600 $D/httpd.conf                     # the password is inside
    printf 'A:*\n' >> $D/httpd.conf
    [ -z "$ONVIF_PASS" ] || printf '/cgi-bin:%s:%s\n' "$ONVIF_USER" "$ONVIF_PASS" >> $D/httpd.conf
    # -f and our own background: the pid of this very httpd is needed (pidof shows the main one too). 9 is the lock,
    # not to be inherited.
    # 0.0.0.0: IPv4 only, otherwise REMOTE_ADDR comes as ::ffff:a.b.c.d and the server takes [::1] for its address.
    setsid /tmp/bin/httpd -f -p "0.0.0.0:$ONVIF_PORT" -h $WWW -c $D/httpd.conf < /dev/null > /dev/null 2>&1 9>&- &
    echo $! > $D/httpd.pid
    sleep 1
    http_pid > /dev/null || { log "httpd FAILED (port $ONVIF_PORT busy?)"; return 1; }
    # WS-Discovery is started by the watcher once there is a network: at boot there is no address yet.
    setsid sh $CUSTOM/svc/onvif.sh watch < /dev/null > /dev/null 2>&1 9>&- &
    echo $! > $D/watch.pid
    if grep -q '^events=' $CONF; then           # goes to the background itself; without it the event service answers with an error
        $BIN/onvif_notify_server -c $CONF -p $D/notify.pid -t $TPL/notify_files 9>&-
        sleep 1
        ntf_pid > /dev/null || log "onvif_notify_server FAILED: $(tail -n2 $D/notify.log 2>/dev/null | tr '\n' ' ')"
    fi
    log "on :$ONVIF_PORT/onvif/device_service, auth $([ -n "$ONVIF_PASS" ] && echo "$ONVIF_USER" || echo off), profiles: $(sed -n 's/^name=//p' $CONF | tr '\n' ' ')"
}

do_status() {
    conf
    printf '{"on":%s,"running":%s,"wsd":%s,"events":%s,"events_on":%s,"port":%s,"user":%s,"auth":%s,"path":"/onvif/device_service","profiles":%s,"ptz":%s}\n' \
        $([ "$ONVIF" = 1 ] && echo true || echo false) $(http_pid > /dev/null && echo true || echo false) \
        $(wsd_pid > /dev/null && echo true || echo false) $(ntf_pid > /dev/null && echo true || echo false) \
        $([ "$ONVIF_EVENTS" = 1 ] && echo true || echo false) "$ONVIF_PORT" "$(js "$ONVIF_USER")" \
        $([ -n "$ONVIF_PASS" ] && echo true || echo false) \
        "$(js "$(sed -n 's/^name=//p' $CONF 2>/dev/null | tr '\n' ' ' | sed 's/ $//')")" \
        $(grep -q '^ptz=1' $CONF 2>/dev/null && echo true || echo false)
}

lock() { exec 9> /tmp/onvif.lock; flock 9; }

case "$1" in
start|restart) lock; do_start ;;
stop)    lock; do_stop; log "stopped" ;;
conf)    lock; conf; [ "$ONVIF" = 1 ] && http_pid > /dev/null && write_conf ;;
watch)   do_watch ;;        # internal, started by start
status)  do_status ;;
*)  echo "usage: $0 start|restart|stop|conf|status" >&2; exit 2 ;;
esac
