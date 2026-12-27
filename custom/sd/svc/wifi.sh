#!/tmp/bin/sh
# custom/wifi.sh — Wi-Fi, запасной канал (ROADMAP_SD 3.4). Вызывают start.sh и HTTP API (/cgi-bin/api/wifi).
#
#   wifi.sh start | restart   по WIFI_* из etc/net.conf (сначала останавливает то, что запущено)
#   wifi.sh stop              всё остановить, wlan0 down
#   wifi.sh status            состояние одной строкой JSON
#   wifi.sh config            настройки WIFI_* одной строкой JSON (пароли сетей не отдаются)
#   wifi.sh scan              найти сети: JSON-массив, сильные первыми
#   wifi.sh apply <старый net.conf>   API уже записал новый net.conf: перезапуск и проверка; не подключилось
#                             за APPLY_WAIT с — вернуть старый файл и перезапустить (состояние в /tmp/wifi/apply)
#   wifi.sh watch             фоновый цикл резервного режима (запускает start)
#
# Модуль здесь НЕ выгружается — отличие от V851SE, где radio_off делал rmmod 8188fu и снимал питание
# по GPIO139. Причины: драйвер atbm603x_comb_wifi комбинированный (Wi-Fi+BLE, его грузит load_drivers
# из start.local.sh, а при стоковой загрузке — run.sh), GPIO питания у этой платы неизвестен, а обратная загрузка
# модуля проверяема только на живой камере — при неудаче Wi-Fi пропал бы до перезагрузки. Поэтому
# radio_on/radio_off поднимают и опускают интерфейс, а ~0,65 МБ памяти драйвера остаются заняты всегда.
# Если понадобится экономия — сначала проверить insmod/rmmod вручную, кабель при этом не трогать.
#
# Программы — стоковые, с карты (<CUSTOM>/wifi, кладёт custom/tools/get_drivers.sh): wpa_supplicant 2.0 (единственный бэкенд nl80211, проверено
# `-h`), wpa_cli 2.0, hostapd 2.6. DHCP — busybox с карты (udhcpc, udhcpd).
# wpa_passphrase и iw в стоке нет: PSK из пароля считает страница (PBKDF2-SHA1), сети ищет wpa_cli.
#
# WIFI_MODE: off | sta (клиент сети) | ap (своя точка доступа). WIFI_BACKUP=1 — включать, только когда
# по кабелю связи нет (нет линка или адреса на eth0) дольше WIFI_WAIT с; линк и адрес вернулись и держатся
# 60 с — Wi-Fi выключается. WIFI_BACKUP=0 — Wi-Fi работает всегда, вместе с eth0.
# Маршрут по умолчанию через wlan0 — с метрикой 10 (eth0 главнее), DNS от wlan0 — только без адреса на eth0.
#
# Первая настройка (WIFI_SETUP=1, по умолчанию): кабеля нет, а сеть не задана или не подключается SETUP_WAIT с, —
# камера поднимает свою точку доступа. Телефон подключается к ней, открывает страницу и вводит сеть (вкладка «Сеть»);
# не подошла — точка возвращается. Если сеть была задана, а к точке никто не подключён, раз в SETUP_TRY с камера
# пробует сеть снова: роутер мог просто перезагружаться. WIFI_MODE=off с сохранёнными сетями — Wi-Fi выключили
# намеренно, точки не будет. Пароль — WIFI_AP_PASS; пуст — создаётся случайный и пишется в net.conf. Имя, пароль и
# адрес страницы лежат в WIFI-SETUP.txt в корне карты.
# Второй интерфейс того же чипа здесь называется p2p0 (у V851SE был wlan1, проверено: оба на phy0):
# на нём ищем сети, когда wlan0 занят точкой доступа.
PATH=/tmp/bin:/usr/sbin:/usr/bin:/sbin:/bin
# CUSTOM не зашивается: у каждой платы он свой (V851SE: /media/custom, ST426: /mnt/sdcard/custom).
# Берём из окружения (его экспортирует start.sh), иначе — от пути скрипта: svc/ внутри CUSTOM.
if [ -z "${CUSTOM:-}" ]; then
    case "$0" in
        */*) _d=${0%/*} ;;
        *)   _d=. ;;
    esac
    CUSTOM=$(cd "$_d/.." 2>/dev/null && pwd)
fi
SVC=$CUSTOM/svc
# wpa_supplicant, wpa_cli, hostapd: с карты; /usr/app/wifi — запасной, есть только при стоковой загрузке.
export PATH=/tmp/bin:$CUSTOM/wifi:/usr/app/wifi:/usr/sbin:/usr/bin:/sbin:/bin
W=/tmp/wifi
IF=wlan0
IF2=p2p0            # второй интерфейс того же радио: сканирование при занятом wlan0
CTL=$W/ctl
UP_HOLD=${UP_HOLD:-60}          # eth0 снова в порядке столько секунд — резервный Wi-Fi выключается
APPLY_WAIT=45       # столько ждём подключения после смены настроек
DRV_WAIT=10         # столько ждём wlan0 после загрузки модуля
SETUP_WAIT=${SETUP_WAIT:-120}   # сеть не подключается столько секунд — точка доступа для настройки
SETUP_TRY=${SETUP_TRY:-180}     # точка без клиентов работает столько, затем снова пробуем сеть
MOD=atbm603x_comb_wifi      # грузит load_drivers; мы его не выгружаем (см. шапку)

log() { logger -t wifi "$*"; }
# uptime через builtin read, а не cut: служба может быть вызвана из API в окружении без /tmp/bin.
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

# MAC wlan0. Модуль здесь не выгружается, поэтому интерфейс есть всегда; запомненное значение
# ($W/mac) остаётся запасным — на случай, если интерфейс всё же исчез (драйвер отвалился по USB).
mac() {
    cat /sys/class/net/$IF/address 2>/dev/null || cat $W/mac 2>/dev/null
}

loaded() { grep -q "^$MOD " /proc/modules; }

# ---------- драйвер ----------
# Модуль грузит load_drivers (start.local.sh), и мы его не трогаем: drv_on только проверяет, что радио
# на месте, drv_off — ничего не делает (см. шапку).
# Интерфейс появляется позже insmod: чип после сброса определяется на USB и получает прошивку (при загрузке
# камеры — секунды через полторы после модуля), поэтому ждём до DRV_WAIT с.
drv_on() {
    local i=0
    while [ ! -d /sys/class/net/$IF ] && loaded && [ $i -lt $((DRV_WAIT * 5)) ]; do
        sleep 0.2
        i=$((i + 1))
    done
    [ -d /sys/class/net/$IF ] && { mkdir -p $W; cat /sys/class/net/$IF/address > $W/mac; return 0; }
    if loaded; then
        log "$MOD загружен, но интерфейса $IF нет"
    else
        log "$MOD не загружен (нет $CUSTOM/wifi/$MOD.ko?); Wi-Fi недоступен"
    fi
    return 1
}

drv_off() { return 0; }     # модуль не выгружаем

# ---------- eth0: есть ли связь по кабелю ----------
eth_ok() {      # линк и адрес (DHCP или статический — оба пишут /tmp/udhcpc.eth0.ip)
    [ "$(cat /sys/class/net/eth0/carrier 2>/dev/null)" = 1 ] && [ -s /tmp/udhcpc.eth0.ip ]
}

# ---------- клиент (STA) ----------
net_block() {   # net_block <ssid> <psk|пароль|пусто> <приоритет>
    [ -n "$1" ] || return 0
    # SSID длиннее 32 байт wpa_supplicant не принимает и молча выходит с кодом 255 — вся
    # настройка Wi-Fi тогда не поднимается, причём БЕЗ диагностики: стоковая сборка собрана
    # с CONFIG_NO_STDOUT_DEBUG=y, в лог не попадает ничего. Проверено на камере: 32 байта
    # принимается, 33 — отвергается. Для кириллицы это всего 16 букв (UTF-8, 2 байта на букву),
    # поэтому пропускаем такую сеть и говорим об этом явно, а остальные поднимаем.
    if [ "$(printf '%s' "$1" | wc -c)" -gt 32 ]; then
        log "сеть '$1' пропущена: SSID длиннее 32 байт ($(printf '%s' "$1" | wc -c)); wpa_supplicant такую не примет"
        return 0
    fi
    echo "network={"
    echo "  ssid=$(hex "$1")"
    echo "  scan_ssid=1"                    # находит и скрытые сети
    if [ -z "$2" ]; then
        echo "  key_mgmt=NONE"
    elif echo "$2" | grep -qiE '^[0-9a-f]{64}$'; then
        echo "  psk=$2"                     # PSK из страницы (PBKDF2), пароль на камере не хранится
    else
        echo "  psk=\"$2\""                 # пароль, вписанный в net.conf руками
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
    # Без -s (вывод в syslog): стоковый wpa_supplicant 2.0 этот ключ НЕ принимает, хотя и печатает
    # его в usage, — с ним он просто выводит usage и выходит, Wi-Fi молча не поднимается.
    # Проверено на камере. Свой лог остаётся в $W/wpa.log, туда же идут ошибки запуска.
    if ! wpa_supplicant -B -i $IF -D nl80211 -c $W/wpa.conf -P $W/wpa.pid > $W/wpa.log 2>&1; then
        log "wpa_supplicant FAILED: $(tail -n2 $W/wpa.log | tr '\n' ' ')"
        return 1
    fi
    # События подключения: после смены сети — DHCP заново (event.sh).
    cat > $W/event.sh <<'EOF'
#!/tmp/bin/sh
# wpa_cli -a: $1 — интерфейс, $2 — CONNECTED | DISCONNECTED
# PATH достаётся от wifi.sh: в нём каталог с wpa_cli. Без него SSID не читается — в логе было
# "connected to ''", а смена сети не сбрасывала аренду DHCP. Проверено на камере.
case "$2" in
CONNECTED)
    ssid=$(wpa_cli -p /tmp/wifi/ctl -i "$1" status | sed -n 's/^ssid=//p')
    logger -t wifi "$1 connected to '$ssid' ($WPA_ID_STR)"
    p=$(cat /tmp/udhcpc.$1.pid 2>/dev/null) || exit 0
    # Та же сеть — продлить аренду; другая — отпустить адрес и получить новый.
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

# ---------- точка доступа (AP) ----------
ap_start() {
    # Те же ограничения, что и у клиента, но hostapd о них хотя бы пишет в свой лог:
    # SSID до 32 байт, пароль WPA2 — 8..63 символа. Проверяем сами, чтобы причина была в syslog.
    if [ "$(printf '%s' "$WIFI_AP_SSID" | wc -c)" -gt 32 ]; then
        log "ap: WIFI_AP_SSID длиннее 32 байт — точка доступа не поднимется"
        return 1
    fi
    case "$(printf '%s' "$WIFI_AP_PASS" | wc -c)" in
        8|9|1[0-9]|2[0-9]|3[0-9]|4[0-9]|5[0-9]|6[0-3]) ;;
        *) log "ap: WIFI_AP_PASS должен быть 8..63 символа (сейчас $(printf '%s' "$WIFI_AP_PASS" | wc -c)) — точка доступа не поднимется"; return 1 ;;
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
    # -s у hostapd 2.6 не проверялся отдельно, но ради единообразия с wpa_supplicant не используем:
    # лог и так пишется в $W/hostapd.log, а молчаливый отказ при старте дороже записи в syslog.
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
    # router и dns обязательны, хотя интернета и DNS-сервера здесь нет. Без них Android считает сеть неполной и
    # открывает http://<камера> через мобильный интернет: телефон подключён, а страницы нет (видели 2026-12-27).
    touch $W/udhcpd.leases
    # pidfile из конфига busybox не пишет (FEATURE_PIDFILE выключен): -f в фоне и свой pid.
    udhcpd -f -S $W/udhcpd.conf < /dev/null > /dev/null 2>&1 &
    echo $! > $W/udhcpd.pid
    echo "$WIFI_AP_IP" > /tmp/udhcpc.$IF.ip
    log "ap on $IF: '$WIFI_AP_SSID' channel $WIFI_AP_CHANNEL, camera $WIFI_AP_IP"
}

# Подключённые к точке: MAC по строке. hostapd_cli в стоке нет, но wpa_cli говорит на том же протоколе.
ap_clients() {
    local m
    m=$(wpa_cli -p $W/hctl -i $IF raw STA-FIRST 2>/dev/null | head -n1)
    while case "$m" in ??:??:??:??:??:??) true ;; *) false ;; esac; do
        echo "$m"
        m=$(wpa_cli -p $W/hctl -i $IF raw "STA-NEXT $m" 2>/dev/null | head -n1)
    done
}

# ---------- точка доступа для первой настройки ----------
setup_wanted() {
    [ $WIFI_SETUP = 1 ] || return 1
    case $WIFI_MODE in
    sta) return 0 ;;
    off) [ -z "$WIFI_SSID$WIFI_SSID2$WIFI_SSID3" ] ;;
    *) return 1 ;;
    esac
}

setup_url() {       # вкладку «Сеть» страница в режиме настройки открывает сама
    case "${HTTP_PORT:-80}" in
    80) echo "http://$WIFI_AP_IP" ;;
    *)  echo "http://$WIFI_AP_IP:$HTTP_PORT" ;;
    esac
}

setup_creds() {     # пароль точки, если его нет, и памятка в корне карты
    local n=$CUSTOM/etc/net.conf f=${CUSTOM%/*}/WIFI-SETUP.txt
    if [ "$(printf '%s' "$WIFI_AP_PASS" | wc -c)" -lt 8 ]; then
        WIFI_AP_PASS=$(tr -dc 'a-hjkmnp-z2-9' < /dev/urandom | head -c 10)
        { [ -f $n ] && tr -d '\r' < $n | grep -v '^WIFI_AP_PASS='; echo "WIFI_AP_PASS='$WIFI_AP_PASS'"; } > $n.new \
            && mv -f $n.new $n && sync || log "setup: пароль точки доступа не записан в $n"
    fi
    cat > $W/setup.txt <<EOF
Настройка Wi-Fi камеры с телефона

1. Включите камеру без сетевого кабеля и подождите: ${WIFI_WAIT} с, а если сеть уже была задана — до $(((WIFI_WAIT + SETUP_WAIT + 59) / 60)) мин.
2. Подключите телефон к сети Wi-Fi: $WIFI_AP_SSID
   Пароль: $WIFI_AP_PASS
   Телефон спросит, остаться ли в сети без интернета, — ответьте «да». Не спросил и страница не
   открывается — выключите на время мобильный интернет.
3. Откройте $(setup_url) (логин admin, пароль — как для SSH).
4. Найдите свою сеть, введите её пароль и нажмите «Применить».
EOF
    cmp -s $W/setup.txt $f || { cp $W/setup.txt $f && sync; } || log "setup: нет записи в $f"
}

setup_on() {
    radio_off
    drv_on && ap_start || return 1
    touch $W/setup
    echo "ap $(up)" > $W/radio
    log "setup: точка доступа '$WIFI_AP_SSID', страница $(setup_url)"
}

# ---------- включить/выключить радио ----------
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
    # Фоновый цикл могли снять посреди включения: процесс уже есть, а pid-файла ещё нет. Такой держал бы wlan0,
    # и следующий запуск падал бы.
    # pkill в нашем busybox нет.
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

# Фоновый цикл: резервный режим (Wi-Fi только пока нет связи по кабелю) и точка доступа для настройки.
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
                radio_on        # включить не вышло — пробуем снова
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
                    log "setup: к точке никто не подключён, пробую сохранённую сеть"
                    radio_off
                    radio_on
                    lost=0
                fi
            elif [ "$radio" = sta ] && setup_wanted; then
                if sta_ok; then lost=0
                elif [ $lost = 0 ]; then lost=$t
                elif [ $((t - lost)) -ge $SETUP_WAIT ]; then
                    log "setup: сеть не подключается ${SETUP_WAIT} с"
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
    # Кабель выдернут, а адрес eth0 остаётся до конца аренды: маршруты через интерфейс без линка не
    # использовать, иначе пакеты в ту же подсеть уходили бы в eth0. ARP — отвечать только своим интерфейсом.
    # wlan0 появляется только при загрузке модуля и берёт настройку из default.
    for c in default eth0 $IF; do
        [ -d /proc/sys/net/ipv4/conf/$c ] && echo 1 > /proc/sys/net/ipv4/conf/$c/ignore_routes_with_linkdown
    done
    echo 1 > /proc/sys/net/ipv4/conf/all/arp_ignore
    echo 2 > /proc/sys/net/ipv4/conf/all/arp_announce
    [ $WIFI_SETUP = 1 ] && setup_creds      # при любом режиме: имя и пароль точки могли сменить
    if [ $WIFI_MODE = off ] && ! setup_wanted; then
        log "Wi-Fi off"
        return 0
    fi
    # Нет модуля — не будет и радио. Самого wlan0 здесь не ждём: в резервном режиме он нужен не сразу,
    # а в постоянном его дождётся drv_on.
    if ! loaded; then
        log "модуль $MOD не загружен (нет $CUSTOM/wifi/$MOD.ko?); Wi-Fi недоступен"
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
        log "Wi-Fi не настроен: без кабеля через ${WIFI_WAIT} с — точка доступа '$WIFI_AP_SSID'"
    elif [ $WIFI_BACKUP = 1 ]; then
        log "Wi-Fi $WIFI_MODE as backup: on after ${WIFI_WAIT} s without eth0"
    fi
    return $rc
}

# ---------- состояние ----------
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
        # Стоковый wpa_cli 2.0 в status частоту НЕ отдаёт (проверено), зато её и скорость линка
        # даёт signal_poll: RSSI, LINKSPEED (Мбит/с), FREQUENCY (МГц). Берём оттуда.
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

# Поиск сетей. Если wpa_supplicant уже работает на wlan0 — через него, иначе временный на p2p0
# (wlan0 может быть занят точкой доступа); p2p0 — тот же phy0, проверено.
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
    # Результаты приходят за 3–6 с: читаем не раньше 5 с и не позже 8 с.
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
        [ -z "$radio" ] && drv_off      # радио выключено — модуль был нужен только для поиска
    fi
    # bssid freq signal flags ssid; SSID с не-ASCII байтами wpa_cli отдаёт как \xNN — декодирует страница.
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

# Применение с откатом: новый net.conf уже на карте, $1 — старый.
do_apply() {
    local old=$1 i radio since state ip why key=0 setup=0
    [ -f $W/setup ] && setup=1
    echo "{\"state\":\"pending\",\"at\":$(up)}" > $W/apply
    sleep 1                                     # дать CGI отдать ответ до того, как пропадёт Wi-Fi
    do_start
    # Кабеля нет — включаем и проверяем сразу, не дожидаясь WIFI_WAIT.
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
            # Неверный пароль: дошло до обмена ключами, и wpa_supplicant временно отключил сеть. В свой лог он
            # об этом не пишет (сборка без отладки). Сеть одна — дальше ждать незачем.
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
        # Сеть так и не задана (сменили, например, пароль точки) — поднять точку сразу, уже с новыми настройками.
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
    # Настраивали через точку доступа — вернуть её сразу, чтобы телефон увидел причину отказа.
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
