#!/tmp/bin/sh
# app/onvif-ptz.sh — PTZ commands for ONVIF. Run by onvif_simple_server (ptz_service) with the lines of
# /tmp/onvif/onvif.conf, which svc/onvif.sh writes.
#
#   move left|right|up|down   move until stop or the end (ContinuousMove)
#   stop [pantilt|zoom|all]
#   abs X,Y,Z                 degrees from the end stop (AbsoluteMove); Z is ignored, there is no zoom
#   rel X,Y,Z                 shift in degrees in the picture: +X right, +Y up (RelativeMove)
#   goto N | save N NAME | del N    presets 1..8; save -1 — into the first free slot
#   home                      the "after boot" slot, or the middle of the travel if it is not set
#   position                  → "pan,tilt,zoom" (degrees)
#   moving                    → 1 — moving or homing, 0 — standing
#   presets                   → lines "N=name,pan,tilt,zoom" (spaces in the name become "_")
#
# The actions are the HTTP API of the page (www/cgi-bin/api, run directly, without httpd): directions, limits and
# presets with thumbnails are in one place. Code 0 — the command is accepted, otherwise the client gets an ONVIF error.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM is not hard-coded: taken from the environment (start.sh exports it), otherwise from the script path.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
APPDIR=$CUSTOM/app
API=$APPDIR/www/cgi-bin/api
STATE=/tmp/vrec.ptz.json
PRESETS=$APPDIR/ptz.conf

# api <section> <query string>: POST; code 0 — "ok":true in the answer. The CGI environment of the ONVIF request is
# overridden.
api() {
    r=$(REQUEST_METHOD=POST PATH_INFO=/$1 QUERY_STRING=$2 CONTENT_LENGTH=0 CONTENT_TYPE= SCRIPT_NAME=/cgi-bin/api \
        sh $API < /dev/null 2>&1)
    case "$r" in *'"ok":true'*) return 0 ;; esac        # by text: quotes inside JSON strings are escaped
    logger -t onvif "ptz $1?$2: $(echo "$r" | tail -n1 | cut -c1-200)"
    return 1
}

# JSON parsing — jf from lib/json.sh (jsonfilter). Without it the position is unknown: the client gets an ONVIF error.
if [ -r $CUSTOM/lib/json.sh ]; then . $CUSTOM/lib/json.sh; fi
type jf > /dev/null 2>&1 || {       # no file or an old one (js, jsn only)
    logger -t onvif "ptz: no jf in $CUSTOM/lib/json.sh: position, limits and presets cannot be read"
    jf() { return 1; }
}

# ptz_read: state from /tmp/vrec.ptz.json with one jsonfilter call → P_ST (state), P_PD, P_TD (degrees), P_PM, P_TM
# (steps per axis), P_PR, P_TR (degrees per axis). The file stays after vrec stops: if the process that wrote it
# (pid) is not alive, everything is empty, code 1.
ptz_read() {
    P_PID= P_ST= P_PD= P_TD= P_PM= P_TM= P_PR= P_TR=
    eval "$(jf -i $STATE -e 'P_PID=@.pid' -e 'P_ST=@.state' -e 'P_PD=@.pan.deg' -e 'P_TD=@.tilt.deg' -e 'P_PM=@.pan.max' \
        -e 'P_TM=@.tilt.max' -e 'P_PR=@.pan.range_deg' -e 'P_TR=@.tilt.range_deg')"
    case "$P_PID" in ''|*[!0-9]*) ;; *) kill -0 "$P_PID" 2>/dev/null && return 0 ;; esac
    P_ST= P_PD= P_TD= P_PM= P_TM= P_PR= P_TR=
    return 1
}

num() { case "$1" in ''|*[!0-9.-]*) return 1 ;; esac; }

case "$1" in
move)
    case "$2" in left|right|up|down) api ptz "move=$2" ;; *) exit 2 ;; esac ;;
stop)
    [ "$2" = zoom ] || api ptz "stop=1" ;;
abs)
    IFS=, read -r x y z <<EOT
$2
EOT
    num "$x" && num "$y" || exit 2
    api ptz "pan=$x&tilt=$y" ;;
rel)
    IFS=, read -r x y z <<EOT
$2
EOT
    num "$x" && num "$y" || exit 2
    # Shift in the picture, like the arrows on the page (step=): +X right, +Y up; the API accounts for the picture
    # rotation and ptz_pan_reverse. Degrees of abs and position are from the end stop, their sign is unrelated.
    for s in "$x right left" "$y up down"; do
        set -- $s
        d=$(echo "$1" | awk '{ v = $1 < 0 ? -$1 : $1; if (v >= 0.05) printf "%.1f", v }')
        [ -n "$d" ] || continue
        case "$1" in -*) dir=$3 ;; *) dir=$2 ;; esac
        api ptz "step=$dir&deg=$d" || exit 1
    done ;;
goto)
    api ptz "goto=$2" ;;
save)
    n=$2
    if [ "$n" = -1 ]; then      # a new preset: the first free slot
        n=
        for i in 1 2 3 4 5 6 7 8; do
            grep -q "^$i " $PRESETS 2>/dev/null || { n=$i; break; }
        done
        [ -n "$n" ] || exit 1
    fi
    api ptz "save=$n&name=$3" ;;
del)
    api ptz "del=$2" ;;
home)
    b=$(sed -n 's/^boot \([1-8]\)$/\1/p' $PRESETS 2>/dev/null | tail -n1)
    if [ -n "$b" ] && grep -q "^$b " $PRESETS; then
        api ptz "goto=$b"
    else
        ptz_read || exit 1
        api ptz "pan_steps=$((P_PM / 2))&tilt_steps=$((P_TM / 2))"
    fi ;;
position)
    ptz_read && [ -n "$P_PD" ] && [ -n "$P_TD" ] || exit 1
    echo "$P_PD,$P_TD,0" ;;
moving)
    ptz_read
    [ "$P_ST" != idle ] && [ -n "$P_ST" ] && echo 1 || echo 0 ;;     # vrec is not running — the head stands still
presets)
    [ -f $PRESETS ] || exit 0
    ptz_read
    tr -d '\r' < $PRESETS | awk -v pm="${P_PM:-8000}" -v pd="${P_PR:-350}" -v tm="${P_TM:-1100}" -v td="${P_TR:-92}" '
        $1 ~ /^[1-8]$/ && NF >= 4 {
            name = $0; sub(/^[ \t]*[^ \t]+[ \t]+[^ \t]+[ \t]+[^ \t]+[ \t]+[^ \t]+[ \t]*/, "", name)
            gsub(/[ \t,=]+/, "_", name); if (name == "") name = "preset" $1
            printf "%d=%s,%.1f,%.1f,0\n", $1, name, $2 * pd / pm, $3 * td / tm
        }' ;;
*)
    echo "usage: $0 move|stop|abs|rel|goto|save|del|home|position|moving|presets ..." >&2; exit 2 ;;
esac
