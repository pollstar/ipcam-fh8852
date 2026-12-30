#!/tmp/bin/sh
# svc/mqtt.sh — MQTT (ROADMAP 3.3): the camera keeps a connection to a broker, publishes its state and zone events,
# takes commands and appears in Home Assistant by itself (MQTT discovery). Called by start.sh and the HTTP API.
#
#   mqtt.sh start | restart    by MQTT* and HOSTNAME from etc/net.conf
#   mqtt.sh stop
#   mqtt.sh status             state as one line of JSON
#
# The clients are mosquitto_sub and mosquitto_pub, built by custom/tools/build_mqtt.sh, in custom/bin, without TLS.
# Two shell processes (mqtt.sh run) and one mosquitto_sub:
#   receiving  mosquitto_sub -d | parsing of lines: commands <prefix>/set/..., own old discovery messages, and by the
#              debug lines (CONNACK, PINGRESP) — connected, reconnected, still alive. It also holds the last will:
#              when the connection is lost, the broker itself publishes <prefix>/status = offline.
#   sending    looks at the vrec state files in /tmp once a second (no processes while nothing changes) and publishes
#              changes with mosquitto_pub: a connection per message, the broker is on the local network.
#
# Topics (<prefix> — MQTT_PREFIX, empty — HOSTNAME; everything except event and commands is retained):
#   <prefix>/status            online | offline (last will)
#   <prefix>/state             JSON every 30 s: app, fps, kbps, sd_free_mb, sd_total_mb, night, ambient,
#                              mem_avail_kb, uptime
#   <prefix>/event/<N>         ON | OFF — an event of zone N is in progress ("Zones" tab)
#   <prefix>/event/<N>/person  ON | OFF — there was a person in this event
#   <prefix>/event             event JSON when it starts and ends (id, zone, src, name, time, dur, active, person, photo)
#   <prefix>/motion, /person   ON | OFF — an event in at least one zone / with a person
#   <prefix>/light             illumination mode: off ir_mono white white_night white_auto
#   <prefix>/rec_mode          recording mode: continuous person zones
#   <prefix>/siren             ON | OFF — the speaker is playing now
# Commands (retained ones are ignored: a retained reboot would otherwise run on every connection):
#   <prefix>/set/light         illumination mode
#   <prefix>/set/rec_mode      continuous | person | zones (restarts vrec)
#   <prefix>/set/siren         ON | OFF
#   <prefix>/set/ptz           1..8 — preset; left right up down — a step; stop
#   <prefix>/set/photo         any message
#   <prefix>/set/reboot        any message
# The actions are the HTTP API of the page (www/cgi-bin/api, run directly, without httpd).
#
# Home Assistant (MQTT_HA=1): <MQTT_HA_PREFIX>/<type>/<device id>/<object>/config, retained, on every connection; the
# device is st426_<MAC>. Zones and PTZ presets are taken from zones.conf and ptz.conf; when they change, the messages
# are updated and the extra ones erased (with an empty message). Video in HA goes through ONVIF or RTSP.
#
# The broker password is MQTT_PASS in net.conf in plain text; the clients get it in the file /tmp/mqtt/cfg (not in ps).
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
APPDIR=$CUSTOM/app
API=$APPDIR/www/cgi-bin/api
D=/tmp/mqtt
VJ=/tmp/vrec.json
EVJ=/tmp/vrec.events.json
SPK=/tmp/vrec.spk.json
STATE_SEC=30
KEEPALIVE=20
LIGHT_MODES="off ir_mono white white_night white_auto"
TAB=$(printf '\t')

log() { logger -t mqtt "$*"; }
JSLIB=
if [ -r $CUSTOM/lib/json.sh ]; then . $CUSTOM/lib/json.sh; fi  # js, jsn — writing; jf, jfv, $JF — parsing (jsonfilter)
type js > /dev/null 2>&1 || { JSLIB="no $CUSTOM/lib/json.sh: strings in JSON are empty"; js() { printf '""'; }; jsn() { echo null; }; }
# json.sh is old (js, jsn only) or missing: without jf <prefix>/state and zone events are not published
type jf > /dev/null 2>&1 || { JSLIB="${JSLIB:+$JSLIB; }no jf in $CUSTOM/lib/json.sh: no <prefix>/state values, no zone events"
    jf() { return 1; }; jfv() { return 1; }; }
[ -z "$JSLIB" ] || logger -t mqtt "$JSLIB"
JF=${JF:-$BIN/jsonfilter}
uptime_s() { read -r up _ < /proc/uptime; up=${up%.*}; }

conf() {
    MQTT=0 MQTT_HOST= MQTT_PORT=1883 MQTT_USER= MQTT_PASS= MQTT_PREFIX= MQTT_HA=1 MQTT_HA_PREFIX=homeassistant HOSTNAME=
    if [ -f $CUSTOM/etc/net.conf ]; then
        tr -d '\r' < $CUSTOM/etc/net.conf > /tmp/mqtt.conf.$$ && . /tmp/mqtt.conf.$$
        rm -f /tmp/mqtt.conf.$$
    fi
    [ -n "$HOSTNAME" ] || HOSTNAME=$(hostname)
    case "$MQTT_PORT" in ''|*[!0-9]*) MQTT_PORT=1883 ;; esac
    case "$MQTT_PREFIX" in *[!A-Za-z0-9_/-]*|/*|*/) MQTT_PREFIX= ;; esac
    PREFIX_SET=$MQTT_PREFIX
    [ -n "$MQTT_PREFIX" ] || MQTT_PREFIX=$HOSTNAME
    case "$MQTT_PREFIX" in ''|*[!A-Za-z0-9_/-]*|/*|*/) MQTT_PREFIX=st426 ;; esac
    case "$MQTT_HA_PREFIX" in ''|*[!A-Za-z0-9_/-]*|/*|*/) MQTT_HA_PREFIX=homeassistant ;; esac
    P=$MQTT_PREFIX
    HA=$MQTT_HA_PREFIX
    hw=$(cat /sys/class/net/eth0/address 2>/dev/null | tr -d ':' | tr A-F a-f)
    DEV=st426_${hw:-000000000000}
}

run_pid() { [ -f $D/pid ] && kill -0 "$(cat $D/pid)" 2>/dev/null && cat $D/pid; }

# ---------- publishing ----------

# pub [-r] <topic> [<message>]: no message — an empty one (with -r it erases the retained). Code 1 — not sent, the
# reason is in $D/error.
pub() {
    r=
    [ "$1" = -r ] && { r=-r; shift; }
    if [ $# -ge 2 ]; then
        e=$($BIN/mosquitto_pub $r -t "$1" -m "$2" 2>&1)
    else
        e=$($BIN/mosquitto_pub $r -t "$1" -n 2>&1)
    fi && return 0
    echo "${e:-mosquitto_pub failed}" > $D/error
    return 1
}

# api <section> <query string>: POST to the HTTP API; busy with another request (409) — two more tries.
api() {
    i=0
    while :; do
        a=$(REQUEST_METHOD=POST PATH_INFO=/$1 QUERY_STRING=$2 CONTENT_LENGTH=0 CONTENT_TYPE= SCRIPT_NAME=/cgi-bin/api \
            sh $API < /dev/null 2>&1)
        case "$a" in *'"ok":true'*) return 0 ;; esac    # by text: quotes inside JSON strings are escaped
        i=$((i + 1))
        case "$a" in *"another request"*) [ $i -lt 3 ] && { sleep 1; continue; } ;; esac
        log "$1?$2: $(echo "$a" | tail -n1 | cut -c1-200)"
        return 1
    done
}

# ---------- Home Assistant discovery ----------

# Lines "topic<TAB>message" of all entities → stdout.
disc_gen() {
    [ "$MQTT_HA" = 1 ] || return 0
    addr=$(cat /tmp/udhcpc.eth0.ip 2>/dev/null)
    [ -n "$addr" ] || addr=$(cat /tmp/udhcpc.wlan0.ip 2>/dev/null)
    dev="\"avty_t\":\"$P/status\",\"dev\":{\"ids\":[\"$DEV\"],\"name\":$(js "$HOSTNAME"),\"mf\":\"ipcam-fh8852\",\"mdl\":\"FH8852V201\""
    dev="$dev,\"sw\":\"$(date -r $APPDIR/vrec +%Y%m%d 2>/dev/null || echo custom)\"${addr:+,\"cu\":\"http://$addr/\"}}"
    ent() {     # ent <type> <object> <name> <the other JSON fields>
        printf '%s/%s/%s/%s/config\t{"name":%s,"uniq_id":"%s_%s",%s,%s}\n' "$HA" "$1" "$DEV" "$2" "$(js "$3")" "$DEV" "$2" "$4" "$dev"
    }
    ent binary_sensor motion "Motion" "\"stat_t\":\"$P/motion\",\"dev_cla\":\"motion\""
    ent binary_sensor person "Person" "\"stat_t\":\"$P/person\",\"dev_cla\":\"occupancy\""
    n=0
    zone_names | while IFS= read -r name; do
        n=$((n + 1))
        ent binary_sensor "zone$n" "$name" "\"stat_t\":\"$P/event/$n\",\"dev_cla\":\"motion\""
        ent binary_sensor "zone${n}_person" "$name: person" "\"stat_t\":\"$P/event/$n/person\",\"dev_cla\":\"occupancy\""
    done
    opts=$(echo "$LIGHT_MODES" | sed 's/[a-z_]*/"&"/g; s/ /,/g')
    ent select light "Illumination" "\"stat_t\":\"$P/light\",\"cmd_t\":\"$P/set/light\",\"options\":[$opts],\"ic\":\"mdi:lightbulb-night\""
    ent select rec_mode "Recording mode" "\"stat_t\":\"$P/rec_mode\",\"cmd_t\":\"$P/set/rec_mode\",\"options\":[\"continuous\",\"person\",\"zones\"],\"entity_category\":\"config\",\"ic\":\"mdi:record-rec\""
    ent switch siren "Siren" "\"stat_t\":\"$P/siren\",\"cmd_t\":\"$P/set/siren\",\"ic\":\"mdi:alarm-light\""
    ent button photo "Photo" "\"cmd_t\":\"$P/set/photo\",\"payload_press\":\"main\",\"ic\":\"mdi:camera\""
    ent button reboot "Restart" "\"cmd_t\":\"$P/set/reboot\",\"dev_cla\":\"restart\",\"entity_category\":\"config\""
    if [ "$(vc ptz 1)" = 1 ]; then
        tr -d '\r' < $APPDIR/ptz.conf 2>/dev/null | while read -r slot _ _ _ name; do
            case "$slot" in [1-8]) ;; *) continue ;; esac
            ent button "preset$slot" "Preset: ${name:-$slot}" "\"cmd_t\":\"$P/set/ptz\",\"payload_press\":\"$slot\",\"ic\":\"mdi:crosshairs-gps\""
        done
    fi
    ent sensor sd_free "Free on the card" "\"stat_t\":\"$P/state\",\"val_tpl\":\"{{ value_json.sd_free_mb }}\",\"dev_cla\":\"data_size\",\"unit_of_meas\":\"MB\",\"state_class\":\"measurement\",\"entity_category\":\"diagnostic\""
}

# A key of vrec.conf (a number or a simple word) or the vrec default: vc <key> <default>
vc() {
    v=$(tr -d '\r' < $APPDIR/vrec.conf 2>/dev/null | sed -n "s/^$1=\([A-Za-z0-9_.\/-]*\)\$/\1/p" | tail -n1)
    echo "${v:-$2}"
}

# Zone names in the order of the zone lines in zones.conf (the zone number is the number of its line, as in vrec).
# zone <src> <on> <mode> <sensitivity> <preset> [@pan,tilt] <points> [name] — see zones.c
zone_names() {
    tr -d '\r' < $APPDIR/zones.conf 2>/dev/null | awk '$1 == "zone" {
        name = $0; f = $7 ~ /^@/ ? 8 : 7
        for (i = 1; i <= f; i++) sub(/^[ \t]*[^ \t]+/, "", name)
        gsub(/^[ \t]+|[ \t]+$/, "", name)
        n++; print name == "" ? "Zone " n : name
    }'
}

# Rebuild the list, publish it (all or only what is new and changed), erase what is gone.
disc_pub() {    # disc_pub all|changed
    NZ=$(zone_names | grep -c .)
    disc_gen > $D/disc.new
    touch $D/disc.cur
    if [ "$1" != all ] && cmp -s $D/disc.new $D/disc.cur; then rm -f $D/disc.new; return 0; fi
    cut -f1 $D/disc.new > $D/disc.topics.new && mv -f $D/disc.topics.new $D/disc.topics
    while IFS="$TAB" read -r t m; do
        [ "$1" = all ] || ! grep -qxF "$t$TAB$m" $D/disc.cur || continue
        pub -r "$t" "$m" || { rm -f $D/disc.new; return 1; }
    done < $D/disc.new
    cut -f1 $D/disc.cur | while IFS= read -r t; do
        grep -qxF "$t" $D/disc.topics || pub -r "$t"
    done
    mv -f $D/disc.new $D/disc.cur
    DISC_N=$(grep -c . $D/disc.cur)
    return 0
}

# ---------- state: vrec files, parsed by the shell ----------

# The poll every 2 s (vj_read, fast_state) parses the text in the shell, without jsonfilter: it is the only place
# where jsonfilter would run all the time. Hence the requirements to vrec: "pid" is the first key of vrec.json, "mode"
# is the first key of the objects "light" and "event". The rare parsing (state every 30 s, zone events) is done by jf.
vj_read() {     # $VJ → $vj if its vrec is alive, otherwise empty. cat and not read: read takes a file byte by byte
    vj=$(cat $VJ 2>/dev/null)
    p=${vj#\{\"pid\":}; p=${p%%,*}
    case "$p" in ''|*[!0-9]*) vj= ;; *) kill -0 "$p" 2>/dev/null || vj= ;; esac
}

app_alive() {   # the application is running (app/run.sh)
    p=
    [ -f /tmp/app.pid ] && read -r p < /tmp/app.pid
    [ -n "$p" ] && kill -0 "$p" 2>/dev/null
}

val() {         # val <text> <beginning, e.g. "light":{"mode":> → $v: value up to , or } without quotes; none — empty
    v=${1#*"$2"}
    [ "$v" != "$1" ] || { v=; return; }
    v=${v%%[,\}]*}
    v=${v#\"}; v=${v%\"}
}

# set_topic <variable name> <topic> <value>: publish with retain, only if the value has changed
set_topic() {
    eval "old=\$last_$1"
    [ "$old" != "$3" ] || return 0
    pub -r "$2" "$3" || return 1
    eval "last_$1=\$3"
}

fast_state() {  # illumination, recording mode, siren
    vj_read
    if [ -n "$vj" ]; then
        val "$vj" '"light":{"mode":' ; [ -z "$v" ] || set_topic light "$P/light" "$v" || return 1
        val "$vj" '"event":{"mode":'
        case "$v" in event) v=person ;; continuous|zones) ;; *) v= ;; esac
        [ -z "$v" ] || set_topic rec_mode "$P/rec_mode" "$v" || return 1
    fi
    s=
    [ -n "$vj" ] && s=$(cat $SPK 2>/dev/null)
    case "$s" in *'"playing":"'*) v=ON ;; *) v=OFF ;; esac            # sound name in quotes or null
    set_topic siren "$P/siren" "$v"
}

full_state() {  # <prefix>/state
    vj_read
    ma=null
    while read -r k x _; do [ "$k" = MemAvailable: ] && { ma=$x; break; }; done < /proc/meminfo
    uptime_s
    m="{\"app\":$([ -n "$vj" ] && echo true || echo false)"
    if [ -n "$vj" ]; then
        # One jsonfilter call, -j: values as JSON text, as in vrec.json (9.9, true, null). In a subshell (the right
        # side of "|"): the exported M_* variables do not get out. An empty pid means parsing failed (no utility, no
        # memory to start it): state is not published this time, otherwise it would be all null with vrec alive.
        vals=$(printf '%s\n' "$vj" | {
            M_PID= M_F= M_K= M_SF= M_ST= M_N= M_A=
            eval "$(jf -j -e 'M_PID=@.pid' -e 'M_F=@.fps' -e 'M_K=@.kbps' \
                -e 'M_SF=@.storage.free_mb' -e 'M_ST=@.storage.total_mb' -e 'M_N=@.light.night' \
                -e 'M_A=@.light.ambient')"
            [ -n "$M_PID" ] || exit 1
            o=",\"fps\":${M_F:-null},\"kbps\":${M_K:-null}"
            echo "$o,\"sd_free_mb\":${M_SF:-null},\"sd_total_mb\":${M_ST:-null},\"night\":${M_N:-null},\"ambient\":${M_A:-null}"
        }) || { [ -n "$st_bad" ] || log "state: cannot parse $VJ with $JF, not published"; st_bad=1; return 0; }
        st_bad=
        m="$m$vals"
    fi
    pub -r "$P/state" "$m,\"mem_avail_kb\":$ma,\"uptime\":$up}"
}

# Zone events: vrec rewrites $EVJ only on changes. While the file is not newer than the mark, no processes are started.
# The file time has a precision of a second, so after a change the file is read on the next tick too.
events() {
    if app_alive; then
        if [ $EVJ -nt $D/ev.stamp ]; then ev_force=2; touch $D/ev.stamp; fi
    elif [ -n "$ev_alive" ]; then
        ev_force=1                              # vrec was stopped: clear the events
    fi
    [ -n "$ev_force" ] || return 0
    ev=
    app_alive && { ev=$(cat $EVJ 2>/dev/null); ev_alive=1; } || ev_alive=
    # the newest event of every zone (the file has new ones first): "zone active person {json}"
    # jsonfilter: three lists over all events (zone, active, person — vrec writes them in every event, the lists are of
    # one length) and the events themselves, one per line; awk only joins them by line number.
    # jfv: only numbers and booleans (1, 0), without export. The file is not empty, its events are not "[]", but there
    # is no zone list — parsing failed: publish nothing (otherwise a running event would go off) and retry on the next tick.
    M_EZ= M_EA= M_EP=
    case "$ev" in ''|'{"events":[]}') ;;
    *)  eval "$(printf '%s\n' "$ev" |
            jfv -e 'M_EZ=@.events[*].zone' -e 'M_EA=@.events[*].active' -e 'M_EP=@.events[*].person')"
        if [ -z "$M_EZ" ]; then
            [ -n "$ev_bad" ] || log "events: cannot parse $EVJ with $JF, not published"
            ev_bad=1
            return 0
        fi ;;
    esac
    ev_bad=
    cur=
    [ -z "$M_EZ" ] || cur=$(printf '%s\n' "$ev" | jf -e '@.events[*]' | awk -v z="$M_EZ" -v a="$M_EA" -v p="$M_EP" '
        BEGIN { split(z, Z, " "); split(a, A, " "); split(p, P, " ") }
        !(Z[NR] in seen) { seen[Z[NR]] = 1; print Z[NR], A[NR] + 0, P[NR] + 0, $0 }')
    any=OFF anyp=OFF z=1
    while [ $z -le ${NZ:-0} ]; do
        on=OFF person=OFF j=
        while read -r n a pp json; do
            [ "$n" = $z ] || continue
            j=$json
            [ "$a" = 1 ] && on=ON && any=ON && [ "$pp" = 1 ] && person=ON && anyp=ON
        done <<EOT
$cur
EOT
        eval "was=\$last_z$z"
        set_topic "z$z" "$P/event/$z" $on || return 1
        set_topic "zp$z" "$P/event/$z/person" $person || return 1
        # the event JSON — when it starts and ends (not on the first publishing after connecting)
        [ -z "$was" ] || [ "$was" = $on ] || [ -z "$j" ] || pub "$P/event" "$j" || return 1
        z=$((z + 1))
    done
    set_topic motion "$P/motion" $any || return 1
    set_topic person "$P/person" $anyp || return 1
    [ "$ev_force" = 2 ] && ev_force=1 || ev_force=
}

forget() {      # publish everything again
    z=1
    while [ $z -le 8 ]; do unset last_z$z last_zp$z; z=$((z + 1)); done
    unset last_light last_rec_mode last_siren last_motion last_person
    ev_force=1
}

# After every connection: online, discovery, all states.
birth() {
    rm -f $D/birth
    pub -r "$P/status" online && disc_pub all || { touch $D/birth; return 1; }
    forget
    sig=$(cat $APPDIR/zones.conf $APPDIR/ptz.conf 2>/dev/null | md5sum)
    events && fast_state && full_state || { touch $D/birth; return 1; }
    rm -f $D/error
    log "published: status, state, $DISC_N discovery messages"
}

send_loop() {
    tick=0 online= hold=0 sig=
    touch -d @0 $D/ev.stamp 2>/dev/null || : > $D/ev.stamp
    while :; do
        if [ -e $D/birth ]; then
            birth && online=1 || online=
        fi
        # a command has just changed the mode and published the new value itself: vrec.json is updated a little later,
        # until then the old value from the file must not be published
        if [ -e $D/hold ]; then rm -f $D/hold; hold=12; fi
        if [ -n "$online" ]; then
            ok=1
            events || ok=
            if [ $hold -gt 0 ]; then
                hold=$((hold - 1))
                [ $hold -gt 0 ] || unset last_light last_rec_mode last_siren
            elif [ $((tick % 2)) = 0 ]; then
                fast_state || ok=
            fi
            if [ $((tick % STATE_SEC)) = 0 ]; then
                full_state || ok=
                # zones or presets were changed on the page: update the HA entities
                now=$(cat $APPDIR/zones.conf $APPDIR/ptz.conf 2>/dev/null | md5sum)
                if [ "$now" != "$sig" ]; then
                    disc_pub changed && sig=$now && ev_force=1 || ok=
                fi
            fi
            if [ -z "$ok" ]; then
                online=
                rm -f $D/seen                   # status: no connection; if receiving is alive, the next PINGRESP brings it back
                log "publish failed: $(head -n1 $D/error 2>/dev/null)"
            fi
        elif [ $((tick % 15)) = 14 ]; then
            touch $D/birth                      # the broker is unreachable: a new try every 15 s
        fi
        sleep 1
        tick=$((tick + 1))
    done
}

# ---------- receiving ----------

command() {     # command <topic without the prefix and set/> <message>
    case "$1" in
    light)
        case " $LIGHT_MODES " in *" $2 "*) ;; *) log "set/light: unknown mode"; return ;; esac
        api light "mode=$2" && touch $D/hold && pub -r "$P/light" "$2" ;;
    rec_mode)
        case "$2" in continuous) n=0 ;; person) n=1 ;; zones) n=2 ;; *) log "set/rec_mode: need continuous, person or zones"; return ;; esac
        api video "rec_mode=$n" && pub -r "$P/rec_mode" "$2" ;;
    siren)
        case "$2" in
        ON|on|1) api speaker "play=siren" && pub -r "$P/siren" ON ;;
        OFF|off|0) api speaker "stop=1" && pub -r "$P/siren" OFF ;;
        *) log "set/siren: need ON or OFF" ;;
        esac ;;
    ptz)
        case "$2" in
        [1-8]) api ptz "goto=$2" ;;
        left|right|up|down) api ptz "step=$2" ;;
        stop) api ptz "stop=1" ;;
        *) log "set/ptz: need 1..8, left, right, up, down or stop" ;;
        esac ;;
    photo)
        api photo "src=main" ;;
    reboot)
        log "reboot requested"
        api reboot ;;
    *)  log "unknown command topic set/$(printf '%s' "$1" | tr -cd 'A-Za-z0-9_/-' | cut -c1-40)" ;;
    esac
}

recv_line() {
    case "$1" in
    "0 $P/set/"*)
        rest=${1#0 "$P"/set/}
        topic=${rest%% *}
        [ "$topic" = "$rest" ] && msg= || msg=${rest#* }
        command "$topic" "$msg" ;;
    "1 $HA/"*"/config "*)                          # retained: our discovery message left at the broker
        t=${1#1 }; t=${t%% *}
        grep -qxF "$t" $D/disc.topics 2>/dev/null || pub -r "$t" ;;
    "0 "*|"1 "*) ;;
    *"received CONNACK (0)"*)
        uptime_s; echo "$up" > $D/seen
        rm -f $D/error
        touch $D/birth
        log "connected to $MQTT_HOST:$MQTT_PORT as $DEV, prefix $P" ;;
    *"received PINGRESP"*)
        uptime_s; echo "$up" > $D/seen ;;
    *"sending CONNECT"*)
        rm -f $D/seen ;;
    Client*) ;;
    *[Ee]rror*|*[Rr]efused*|*[Uu]nable*|*"not "*)
        rm -f $D/seen
        echo "$1" > $D/error
        log "$1" ;;
    esac
}

recv_loop() {   # through a fifo and not "|": the reading loop stays in this shell, without a third process
    mkfifo $D/rx
    while :; do
        $BIN/mosquitto_sub -i "$DEV" -k $KEEPALIVE -d -F '%r %t %p' \
            --will-topic "$P/status" --will-payload offline --will-retain \
            -t "$P/set/#" -t "$HA/+/$DEV/+/config" > $D/rx 2>&1 &
        sub=$!
        while IFS= read -r line; do recv_line "$line"; done < $D/rx
        wait $sub               # only it: a bare wait would also wait for send_loop, that is forever
        rm -f $D/seen
        sleep 10
    done
}

# ---------- start ----------

do_run() {      # daemon: a session of its own (setsid), stop kills the whole group
    conf
    export XDG_CONFIG_HOME=$D/cfg
    send_loop &
    recv_loop
}

do_stop() {     # do_stop [purge]: purge — erase discovery at the broker (MQTT is being turned off)
    p=$(run_pid) || { rm -f $D/pid; return 0; }
    if [ -f $D/prefix ] && [ -f $D/seen ]; then
        export XDG_CONFIG_HOME=$D/cfg
        if [ "$1" = purge ] && [ -f $D/disc.topics ]; then
            while IFS= read -r t; do timeout 5 $BIN/mosquitto_pub -r -n -t "$t" 2>/dev/null || break; done < $D/disc.topics
        fi
        timeout 5 $BIN/mosquitto_pub -r -t "$(cat $D/prefix)/status" -m offline 2>/dev/null
    fi
    kill -TERM -- "-$p" 2>/dev/null
    i=0
    while kill -0 "$p" 2>/dev/null && [ $i -lt 5 ]; do sleep 1; i=$((i + 1)); done
    kill -9 -- "-$p" 2>/dev/null
    rm -f $D/pid $D/seen $D/birth $D/hold
}

do_start() {
    conf
    if [ "$MQTT" != 1 ] || [ -z "$MQTT_HOST" ]; then
        do_stop purge
        rm -rf $D
        log "off ($([ "$MQTT" = 1 ] && echo "MQTT_HOST is empty" || echo "MQTT=$MQTT") in net.conf)"
        return 0
    fi
    do_stop
    [ -x $BIN/mosquitto_sub ] && [ -x $BIN/mosquitto_pub ] || { log "no mosquitto_sub, mosquitto_pub in $BIN"; return 1; }
    [ -x "$JF" ] || log "no $JF: no <prefix>/state values, no zone events (custom/tools/build_jsonfilter.sh, deploy bin/jsonfilter)"
    rm -rf $D
    mkdir -p $D/cfg
    for f in mosquitto_pub mosquitto_sub; do
        : > $D/cfg/$f
        chmod 600 $D/cfg/$f                     # the password is inside
        printf -- '-h %s\n-p %s\n' "$MQTT_HOST" "$MQTT_PORT" >> $D/cfg/$f
        [ -z "$MQTT_USER" ] || printf -- '-u %s\n' "$MQTT_USER" >> $D/cfg/$f
        [ -z "$MQTT_PASS" ] || printf -- '-P %s\n' "$MQTT_PASS" >> $D/cfg/$f
    done
    echo "$P" > $D/prefix
    disc_gen | cut -f1 > $D/disc.topics         # before subscribing: receiving tells stale discovery messages by it
    setsid sh $CUSTOM/svc/mqtt.sh run < /dev/null > /dev/null 2>&1 9>&- &
    echo $! > $D/pid
    log "on: broker $MQTT_HOST:$MQTT_PORT, user ${MQTT_USER:--}, prefix $P, Home Assistant discovery $([ "$MQTT_HA" = 1 ] && echo "$HA" || echo off)"
}

do_status() {
    conf
    connected=false since=null
    if run_pid > /dev/null && [ -f $D/seen ]; then
        uptime_s
        read -r s < $D/seen
        [ $((up - s)) -le $((KEEPALIVE * 2 + 10)) ] && connected=true
    fi
    printf '{"on":%s,"running":%s,"connected":%s,"host":%s,"port":%s,"user":%s,"auth":%s,"prefix":%s,"prefix_set":"%s","ha":%s,"ha_prefix":%s,"device":"%s","entities":%s,"error":%s}\n' \
        $([ "$MQTT" = 1 ] && echo true || echo false) $(run_pid > /dev/null && echo true || echo false) $connected \
        "$(js "$MQTT_HOST")" "$MQTT_PORT" "$(js "$MQTT_USER")" $([ -n "$MQTT_PASS" ] && echo true || echo false) \
        "$(js "$P")" "$PREFIX_SET" $([ "$MQTT_HA" = 1 ] && echo true || echo false) "$(js "$HA")" "$DEV" \
        "$(n=0; [ -f $D/disc.topics ] && n=$(grep -c . $D/disc.topics); echo $n)" "$(js "$(head -n1 $D/error 2>/dev/null | cut -c1-200)")"
}

lock() { exec 9> /tmp/mqtt.lock; flock 9; }

case "$1" in
start|restart) lock; do_start ;;
stop)    lock; do_stop; log "stopped" ;;
run)     do_run ;;
status)  do_status ;;
*)  echo "usage: $0 start|restart|stop|status" >&2; exit 2 ;;
esac
