#!/tmp/bin/sh
# <CUSTOM>/svc/logsd.sh — копия логов из RAM на карту, запускает start.sh в фоне (setsid).
#
# Логи живут в tmpfs: /tmp/app.log (vrec, run.sh) и /var/log/messages (syslogd). Раз в LOG_PERIOD секунд
# новые строки дописываются на карту кусками по LOG_LINES строк. Корень — раздел записей из
# /tmp/rec.ready (его отдаёт start.local.sh), на ST426 это p2 /mnt/rec:
#   /mnt/rec/log/b00042/app-00001.log, app-00002.log, ... sys-00001.log, ...
# b00042 — номер загрузки (часы до NTP показывают 1970, по времени загрузки не различить).
# Пока карта не готова (/tmp/rec.ready), строки копятся в RAM и уходят на карту, когда она появится.
# Старые загрузки удаляются, когда каталог log больше LOG_KEEP_MB.
# /tmp/app.log ограничен LOG_RAM_KB: больше — переносится в /tmp/app.log.1 и обнуляется (как syslogd -s -b 1).
# Строки, которые ушли из RAM, не попав на карту, считаются: lost_ev (случаев) и lost_ln (строк) — в syslog
# и в /tmp/logsd.state. Теряются они, когда файл в RAM сменился больше одного раза за LOG_PERIOD (число строк
# тогда — оценка снизу) или когда файл сменился, а карты ещё нет (число точное).
#
# Настройки — custom/etc/log.conf, перечитываются каждый цикл: LOG_SD=0 выключает запись на карту без
# перезапуска (API: POST /cgi-bin/api/logsd?on=0|1). Свой лог — в syslog, тег logsd.
# CUSTOM не зашивается: у каждой платы он свой (V851SE: /media/custom, ST426: /mnt/sdcard/custom).
# Берём из окружения (его экспортирует start.sh), иначе — от пути скрипта: svc/ внутри CUSTOM.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
CONF=$CUSTOM/etc/log.conf
STATE=/tmp/logsd.state          # для API: включено ли, куда пишет
APPLOG=/tmp/app.log
SYSLOG=/var/log/messages
PATH=/tmp/bin:$PATH
export LC_ALL=C                 # awk length() — байты

say() { logger -t logsd "$*"; }

conf() {
    LOG_SD=1 LOG_LINES=200 LOG_PERIOD=10 LOG_KEEP_MB=200 LOG_RAM_KB=128
    [ -f $CONF ] && tr -d '\r' < $CONF > /tmp/log.conf && . /tmp/log.conf
    case "$LOG_LINES" in ''|*[!0-9]*|0) LOG_LINES=200 ;; esac
    case "$LOG_PERIOD" in ''|*[!0-9]*|0) LOG_PERIOD=10 ;; esac
    case "$LOG_KEEP_MB" in ''|*[!0-9]*) LOG_KEEP_MB=200 ;; esac
    case "$LOG_RAM_KB" in ''|*[!0-9]*) LOG_RAM_KB=128 ;; esac
}

# Состояние источника (переменные с префиксом): ino — inode файла, off — сколько байт уже отправлено,
# n — номер текущего куска, c — строк в нём.
app_ino= app_off=0 app_n=1 app_c=0
sys_ino= sys_off=0 sys_n=1 sys_c=0
lost_ev=0 lost_ln=0

# lost <префикс> <строк> <почему>
lost() {
    lost_ev=$((lost_ev + 1)) lost_ln=$((lost_ln + $2))
    say "$1: lost $2 lines ($3); $lost_ln lines lost in $lost_ev cases since boot"
}

# lines_from <файл> <с байта>: сколько строк в файле после байта off.
lines_from() { tail -c +$(($2 + 1)) "$1" 2>/dev/null | wc -l; }

# ship <файл> <с байта> <до байта> <префикс>: строки файла [off, end) → куски на карте.
# Неполная последняя строка (без \n) не берётся. Обновляет ${p}_n, ${p}_c; печатает число отправленных байт.
ship() {
    tail -c +$(($2 + 1)) "$1" 2>/dev/null | head -c $(($3 - $2)) | awk -v dir="$DIR" -v pre="$4" \
        -v n="$(eval echo \$${4}_n)" -v c="$(eval echo \$${4}_c)" -v max="$LOG_LINES" -v L=$(($3 - $2)) '
        { used += length($0) + 1
          if (used > L) { used -= length($0) + 1; exit }
          if (c >= max) { close(f); n++; c = 0 }
          f = sprintf("%s/%s-%05d.log", dir, pre, n)
          print >> f; c++ }
        END { print used + 0, n, c }'
}

# pump <префикс> <файл> <ротированный файл>: отправить новое; при смене inode — сначала хвост старого.
pump() {
    p=$1 f=$2 old=$3
    set -- $(stat -c '%i %s' "$f" 2>/dev/null)
    ino=${1:-0} size=${2:-0}
    eval "pino=\$${p}_ino poff=\$${p}_off"
    if [ -n "$pino" ] && [ "$ino" != "$pino" ]; then           # файл заменён (ротация, run.sh restart)
        set -- $(stat -c '%i %s' "$old" 2>/dev/null)
        oino=${1:-0} osize=${2:-0}
        if [ "$oino" != "$pino" ]; then
            # Файл сменился больше одного раза: остаток того, что читали, потерян (и, возможно, целые файлы
            # между). Оценка снизу — столько же байт в $old, по его средней длине строки. Сам $old новее и не
            # отправлен: он идёт на карту целиком.
            est=0
            [ "$osize" -gt "$poff" ] && est=$(( (osize - poff) * $(wc -l < "$old") / osize ))
            lost $p $est "replaced more than once in $LOG_PERIOD s, estimate"
            poff=0
        fi
        if [ "$osize" -gt "$poff" ]; then
            if [ -n "$DIR" ]; then
                ship "$old" "$poff" "$osize" $p > /tmp/logsd.out \
                    && read used n c < /tmp/logsd.out && eval "${p}_n=$n ${p}_c=$c" && wrote=1
            else
                lost $p "$(lines_from "$old" "$poff")" "replaced before the card is ready"
            fi
        fi
        poff=0
    fi
    [ "$size" -lt "$poff" ] && poff=0                           # обнулён
    eval "${p}_ino=$ino"
    if [ -z "$DIR" ]; then                                      # карты нет — копим в RAM
        eval "${p}_off=$poff"
        return
    fi
    if [ "$size" -gt "$poff" ]; then
        ship "$f" "$poff" "$size" $p > /tmp/logsd.out && read used n c < /tmp/logsd.out
        poff=$((poff + used))
        eval "${p}_n=$n ${p}_c=$c"
        [ "$used" -gt 0 ] && wrote=1
    fi
    eval "${p}_off=$poff"
}

# Каталог log больше LOG_KEEP_MB — удалить старые загрузки; если осталась только текущая — её старые куски.
trim() {
    [ "$LOG_KEEP_MB" -gt 0 ] || return
    while [ "$(du -sk "$ROOT" | cut -f1)" -gt $((LOG_KEEP_MB * 1024)) ]; do
        oldest=$(ls -d "$ROOT"/b[0-9]* 2>/dev/null | head -n1)
        if [ -n "$oldest" ] && [ "$oldest" != "$DIR" ]; then
            rm -rf "$oldest"
            say "removed $oldest (log over $LOG_KEEP_MB MB)"
        else
            f=$(ls "$DIR"/*.log 2>/dev/null | sort -t- -k2 | head -n1)
            [ -n "$f" ] || break
            case "$f" in */app-$(printf %05d $app_n).log|*/sys-$(printf %05d $sys_n).log) break ;; esac
            rm -f "$f"
        fi
    done
}

# Каталог этой загрузки на карте: при первом появлении карты.
open_dir() {
    ROOT=$(cat /tmp/rec.ready)/log
    mkdir -p "$ROOT" || return 1
    b=$(cat "$ROOT/last_boot" 2>/dev/null)
    case "$b" in ''|*[!0-9]*) b=0 ;; esac
    b=$((b + 1))
    echo $b > "$ROOT/last_boot"
    DIR=$ROOT/$(printf b%05d $b)
    mkdir -p "$DIR" || return 1
    say "logs to $DIR, $LOG_LINES lines per file"
    trim
}

DIR= ROOT= on=
while :; do
    conf
    if [ "$LOG_SD" = 1 ]; then
        if [ -z "$DIR" ] && [ -f /tmp/rec.ready ]; then
            open_dir || DIR=
        fi
        [ "$on" = 1 ] || { [ -n "$on" ] && say "on"; on=1; }
        echo "{\"on\":true,\"dir\":\"${DIR}\",\"lines\":$LOG_LINES,\"period\":$LOG_PERIOD,\"lost\":$lost_ev,\"lost_lines\":$lost_ln}" > $STATE
        wrote= nb_app=$app_n nb_sys=$sys_n
        pump app $APPLOG $APPLOG.1
        pump sys $SYSLOG $SYSLOG.0
        if [ -n "$wrote" ]; then
            sync
            [ "$app_n" != "$nb_app" ] || [ "$sys_n" != "$nb_sys" ] && trim
        fi
    else
        # Выключено: не отправлять, а отметить всё как прочитанное — после включения пойдут только новые строки.
        [ "$on" = 0 ] || { [ -n "$on" ] && say "off"; on=0; }
        echo "{\"on\":false,\"dir\":\"${DIR}\",\"lines\":$LOG_LINES,\"period\":$LOG_PERIOD,\"lost\":$lost_ev,\"lost_lines\":$lost_ln}" > $STATE
        for p in app sys; do
            [ $p = app ] && f=$APPLOG || f=$SYSLOG
            set -- $(stat -c '%i %s' $f 2>/dev/null)
            eval "${p}_ino=${1:-0} ${p}_off=${2:-0}"
        done
    fi
    # RAM: /tmp/app.log не больше LOG_RAM_KB. Копия в .1 и обнуление; не отправленное досылается из копии.
    size=$(stat -c %s $APPLOG 2>/dev/null || echo 0)
    if [ "$size" -gt $((LOG_RAM_KB * 1024)) ]; then
        cp $APPLOG $APPLOG.1 && : > $APPLOG     # vrec пишет с O_APPEND, после обнуления — с начала
        # Дописанное после stat успело попасть в копию — отправить оттуда.
        if [ -n "$DIR" ] && [ "$on" = 1 ]; then
            s1=$(stat -c %s $APPLOG.1)
            if [ "$s1" -gt "$app_off" ]; then
                ship $APPLOG.1 "$app_off" "$s1" app > /tmp/logsd.out && read used n c < /tmp/logsd.out \
                    && app_n=$n app_c=$c
            fi
        elif [ "$on" = 1 ]; then                # карты нет: не отправленное из копии уже не уйдёт
            lost app "$(lines_from $APPLOG.1 "$app_off")" "over LOG_RAM_KB before the card is ready"
        fi
        app_ino=$(stat -c %i $APPLOG) app_off=0
    fi
    sleep "$LOG_PERIOD"
done
