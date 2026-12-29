# start.local.sh — платформенные шаги этой камеры (ST426-8M, Fullhan FH8852V201).
# Лежит рядом со start.sh на карте: <CUSTOM>/start.local.sh. Общий start.sh подключает
# этот файл через "." один раз в начале и зовёт функции local_early (до сети) и
# local_late (перед приложением), если они определены. Контракт — ipcam-core/doc/runtime.md.
#
# Сюда идёт всё, чего нет у другой камеры: модули ядра, разделы носителя, диагностика,
# обходы вендорских особенностей. Общего кода здесь быть не должно.
#
# Хук, которому важен свой код возврата, обязан кончиться явным return: иначе код достанется
# от последней команды, а log почти всегда успешен.

# ---------- модули ядра ----------
# Повторяет стоковый driver/load_driver.sh, но с карты: при загрузке «карта → своё» appfs не
# монтируется, /usr/app пуст и модули никто не грузит. Файлы кладёт custom/tools/get_drivers.sh.
# При стоковой загрузке с хуком config/init модули к этому моменту уже загружены: такие
# пропускаем, а GPIO не трогаем, чтобы не сбросить работающий сенсор и Wi-Fi.
# Только builtin'ы, insmod и cat: функция обязана работать и на стоковом busybox.
DRV=$CUSTOM/driver

mod_loaded() {
    while read -r _m _rest; do
        [ "$_m" = "$1" ] && return 0
    done < /proc/modules
    return 1
}

# mod_load <модуль> [параметры] — из текущего каталога; уже загруженный пропускает.
mod_load() {
    _mod=$1; shift
    mod_loaded "$_mod" && return 0
    if _err=$(insmod "$_mod.ko" "$@" 2>&1); then
        _loaded="$_loaded $_mod"
        return 0
    fi
    log "insmod $_mod.ko FAILED: $_err"
    return 1
}

# У ядра Fullhan каталоги называются GPIO13, а не gpio13.
set_gpio() {
    if [ ! -d /sys/class/gpio/GPIO$1 ]; then
        echo $1 > /sys/class/gpio/export
        echo out > /sys/class/gpio/GPIO$1/direction
    fi
    echo $2 > /sys/class/gpio/GPIO$1/value
}

load_drivers() {
    if [ ! -f $DRV/vmm.ko ]; then
        log "drivers: нет $DRV/vmm.ko — модули не загружены (custom/tools/get_drivers.sh, затем deploy.sh)"
        return 1
    fi
    _loaded= _rc=0 _pwd=$PWD
    # xbus_rpc открывает прошивку ARC по имени из fn= относительно текущего каталога.
    cd $DRV || return 1

    # Первые три — основа: без любого из них остальные не загрузятся, дальше не идём.
    # Адрес mmz — граница mem=38400K из bootargs: при смене mem= пересчитать.
    mod_load vmm mmz=anonymous,0,0xA2580000,26624K anony=1 || { cd "$_pwd"; return 1; }
    if ! mod_loaded xbus_rpc; then
        # Сенсор и Wi-Fi держим в сбросе, пока поднимается ARC. У Wi-Fi полярность обратная.
        set_gpio 13 0
        set_gpio 47 1
        mod_load xbus_rpc fn=rtthread_arc.bin fa=0xbff80000 || _rc=1
        set_gpio 13 1
        set_gpio 47 0
        [ $_rc = 0 ] || { cd "$_pwd"; return 1; }
    fi
    mod_load media_process || { cd "$_pwd"; return 1; }

    # bgm — аппаратная модель фона для детекции движения (board.mk: FEAT_MOTION=1). Сток его не
    # грузит. Зависит только от media_process; стоит последним, чтобы не менять стоковый порядок.
    for _name in isp enc jpeg nna motor bgm; do
        mod_load $_name || _rc=1
    done
    # Wi-Fi+BLE: прошивка чипа и весь стек внутри модуля, wifi_bt_comb=1 — как у стока. Последним: без него
    # видео и кабель работают.
    if cd $CUSTOM/wifi 2>/dev/null; then
        mod_load atbm603x_comb_wifi wifi_bt_comb=1 || _rc=1
    else
        log "drivers: нет $CUSTOM/wifi — Wi-Fi не будет (custom/tools/get_drivers.sh, затем deploy.sh)"
    fi
    cd "$_pwd"
    log "drivers: загружены${_loaded:- — ничего, все уже были}"
    return $_rc
}

# ---------- энтропия ----------
# Аппаратного ГСЧ в стоковом ядре нет, прерываний мало: само оно набирает энтропию к ~118-й
# секунде (dmesg: "crng init done"), и до тех пор getrandom() блокируется — dropbear принимает
# соединение, но не отдаёт баннер. Поэтому храним на карте seed от прошлой работы: seedrng
# (applet своего busybox) отдаёт его ядру с зачётом энтропии и тут же пишет на его место новый,
# так что один seed дважды не используется.
# Засчитывается только seed.credit — записанный, когда генератор уже был готов. На новой карте
# его нет: первая загрузка ждёт по-старому, а фоновый цикл запишет seed для следующей.
# Файл секретный, как и ключ хоста рядом: в git и на другую камеру не копировать.
SEED_DIR=$CUSTOM/etc/seedrng

seed_random() {
    [ -n "$BB" ] || return 0            # в стоковом busybox seedrng нет
    mkdir -p $SEED_DIR
    _err=$($BB seedrng -d $SEED_DIR 2>&1) || log "seedrng: $_err"
    if [ -f $SEED_DIR/seed.credit ]; then
        log "random: генератор готов, seed на следующую загрузку записан"
        return 0
    fi
    log "random: готового seed нет — SSH ответит через ~2 минуты, со следующей загрузки сразу"
    (
        _i=0
        while [ $_i -lt 60 ] && [ ! -f $SEED_DIR/seed.credit ]; do
            sleep 10
            $BB seedrng -d $SEED_DIR
            _i=$((_i+1))
        done
    ) < /dev/null > /dev/null 2>&1 &
    return 0
}

# ---------- сторожевой таймер ----------
# bin/wdog (src/plat/wdog.c) взводит /dev/watchdog: зависшая камера сбрасывается сама через ~35 с. Он же перезагружает её,
# если приложение должно работать (/tmp/app.want, ставит run.sh), а кадров нет 5 минут.
# Не взводить — файл etc/wdog.off. Снять на ходу — kill -INT, с -9 камера сбросится.
start_wdog() {
    [ -x $CUSTOM/bin/wdog ] || { log "wdog: нет $CUSTOM/bin/wdog — зависшая камера сама не перезагрузится"; return 0; }
    [ -f $CUSTOM/etc/wdog.off ] && { log "wdog: выключен (etc/wdog.off)"; return 0; }
    for _p in /proc/[0-9]*/comm; do     # повторный запуск start.sh; pidof в стоковом busybox нет
        read -r _c 2>/dev/null < $_p && [ "$_c" = wdog ] && return 0
    done
    $CUSTOM/bin/wdog -t 16 -a 300 -n 3 -c $CUSTOM/etc/wdog.count \
        -r "PATH=/tmp/bin:\$PATH; sh $CUSTOM/app/run.sh stop; sync; reboot" < /dev/null > /dev/null 2>&1 &
    log "wdog: запущен, pid $! (взведён ли — dmesg | grep wdog)"
}

# ---------- до сети ----------
local_early() {
    # Паника ядра — перезагрузка через 5 с, а не зависание до снятия питания. Вендорские драйверы видео роняют
    # ядро, если разбирать их под идущими кадрами. От смерти vrec защищает сторож (plat/video_guard.c),
    # это страховка на остальные случаи. Oops тоже считаем паникой: после него видео без перезагрузки всё равно не поднять.
    echo 5 > /proc/sys/kernel/panic
    echo 1 > /proc/sys/kernel/panic_on_oops

    start_wdog              # до модулей ядра: зависание при их загрузке тоже накрыть

    seed_random

    # debugfs: счётчики и буферы медиа-подсистемы (/sys/kernel/debug/...) — пригодится
    # при отладке видеотракта (этап 4.3). Стоковый /bin/mount умеет debugfs.
    grep -q " /sys/kernel/debug " /proc/mounts \
        || mount -t debugfs none /sys/kernel/debug 2>/dev/null \
        || log "debugfs mount FAILED"

    load_drivers

    # Убить процесс по имени исполняемого файла. killall в стоковом busybox может
    # отсутствовать, поэтому идём по /proc сами.
    # Сравнивается ИМЕННО имя процесса, а не вся командная строка: подстрока по cmdline
    # убивает любой процесс, который это имя лишь упоминает, — в том числе сам хук (имя
    # скрипта попадает в его argv) и свой telnetd, запущенный start.sh позже.
    # Проверено на прогоне: на подстроке скрипт убивал собственный шелл.
    # Себя и своего родителя не трогаем ни при каком совпадении.
    #
    # Имя берём из /proc/N/comm. Это единственный надёжный источник здесь: local_early
    # работает ДО того, как start.sh поставит свой busybox, то есть в стоковом окружении,
    # а в нём (проверено на живой камере) НЕТ ни readlink, ни tr, ни head, ни killall —
    # /proc/N/exe читается только через `ls -l`, а не readlink. `cat /proc/N/comm` работает.
    # Ограничение comm: имя обрезано до 15 символов (TASK_COMM_LEN). Нам хватает:
    # "system_wapper" — 13, "telnetd" — 7. Имя длиннее 15 символов сюда передавать нельзя.
    kill_by_name() {
        _n=$1 _found=0
        for _p in /proc/[0-9]*; do
            _pid=${_p##*/}
            [ "$_pid" = "$$" ] && continue
            [ "$_pid" = "$PPID" ] && continue
            _cmd=$(cat "$_p/comm" 2>/dev/null)
            if [ "$_cmd" = "$_n" ]; then
                kill "$_pid" 2>/dev/null && _found=$((_found+1))
            fi
        done
        [ "$_found" -gt 0 ] && log "$_n: killed $_found"
        return 0
    }

    # ВРЕМЕННАЯ МЕРА (до этапа 4.4): вендорский system_wapper — RCE от root без
    # аутентификации на UDP 6789, сокет на 0.0.0.0 (doc/stock-firmware.md → «system_wapper»). Стоковый
    # run.sh запускает его ДО нашего хука, поэтому гасим здесь. Уйдёт вместе со стоковым
    # run.sh, когда своя точка входа заменит вендорскую целиком.
    kill_by_name system_wapper

    # ВРЕМЕННАЯ МЕРА (до этапа 4.4): вендорский telnetd -p 2360 защищён только паролем root
    # и стартует до хука. Свой telnetd start.sh поднимает только по файлу-флагу etc/telnet,
    # а штатный доступ — dropbear:22. Чтобы два telnetd не делили порт и чтобы вендорский не
    # остался торчать с паролем, который мы не меняем, гасим его здесь.
    # Гасим ДО того, как start.sh поднимет свой telnetd/dropbear (local_early идёт раньше),
    # поэтому своего этим не заденем.
    #
    # НО: гасить можно, только если есть ЧЕМ зайти взамен. Одного bin/dropbear мало —
    # dropbear пускает по /etc/passwd+/etc/shadow, а своих пользователей туда добавляет
    # start.sh из etc/passwd.add и etc/shadow.add. Нет этих файлов — dropbear поднимется,
    # но пустит разве что под стоковым root, чей пароль мы больше не подменяем (эта подмена
    # убрана из точки входа в 3.2). Поэтому условие — наличие именно учётных данных:
    #   etc/passwd.add (+ shadow.add или authorized_keys) при собранном dropbear,
    #   либо файл-флаг etc/telnet (свой telnetd, отладка).
    # Иначе оставляем вендорский telnetd: он сейчас единственный вход, и отрезать его,
    # не заведя замену, значит остаться без доступа до перепрошивки appfs.
    _have_ssh=0
    [ -x $CUSTOM/bin/dropbear ] && [ -f $CUSTOM/etc/passwd.add ] \
        && { [ -f $CUSTOM/etc/shadow.add ] || [ -f $CUSTOM/etc/authorized_keys ]; } && _have_ssh=1
    if [ "$_have_ssh" = 1 ] || [ -f $CUSTOM/etc/telnet ]; then
        kill_by_name telnetd
    else
        log "нет своих учётных данных (etc/passwd.add + shadow.add/authorized_keys) и нет etc/telnet — вендорский telnetd:2360 оставлен как единственный доступ"
    fi

    return 0
}

# ---------- перед приложением ----------
# ---------- определение типа камеры по заводскому config (mtd3) ----------
# У экземпляров WS03T на одном SoC РАЗНОЕ железо (проверено: ход PTZ 2770 против 8000,
# направления осей, схема ламп). Заводской config (jffs2, mtd3) хранит это в hw.conf и
# присутствует на любой камере. Наше окружение его не монтирует штатно (берём свой net.conf
# с карты), но для автоопределения монтируем ro на миг и читаем.
#
# ЧТО ДЕЛАЕМ:
#  - все железные параметры hw.conf пишем в $CUSTOM/hw.detected и в лог как ПОДСКАЗКИ;
#  - АВТОПРИМЕНЯЕМ только то, что маппится в наш конфиг один-к-одному и проверено:
#    max_ptz_horizontal_step -> ptz_pan_steps, max_ptz_vertical_step -> ptz_tilt_steps.
#    Прочее (ptz_*_convert, скорости, lamp_type, ircut) у нас устроено иначе (своя модель
#    light, направление осей знаком шагов) — слепой перенос сломал бы поведение, поэтому
#    только показываем, настраивается осознанно в vrec.conf.
#  - автозначение дописываем в vrec.conf ТОЛЬКО если ключа там ещё нет: ручная правка и
#    HTTP API (conf_write сохраняет чужие ключи) имеют приоритет навсегда.
HW_MTD=/dev/mtdblock3
hw_detect() {
    local mnt=/tmp/factory_cfg hw pan tilt

    [ -b $HW_MTD ] || { log "hw: нет $HW_MTD — определение типа пропущено"; return 0; }
    mkdir -p $mnt
    if ! mount -t jffs2 -o ro $HW_MTD $mnt 2>/dev/null; then
        log "hw: не смонтировать заводской config ($HW_MTD) — тип не определён"
        return 0
    fi
    hw=$mnt/hw.conf
    if [ ! -f $hw ]; then
        log "hw: в заводском config нет hw.conf — тип не определён"
        umount $mnt 2>/dev/null; return 0
    fi

    # Подсказки: все железные ключи на карту и в лог (значения — как есть у вендора).
    tr -d '\r' < $hw > $CUSTOM/hw.detected
    log "hw: заводской hw.conf -> $CUSTOM/hw.detected (подсказки по железу)"
    for k in max_ptz_horizontal_step max_ptz_vertical_step ptz_horizontal_convert \
             ptz_vertical_convert ptz_horizontal_speed ptz_vertical_speed lamp_type \
             infraredlamp_level whitelamp_level ircut_convert; do
        v=$(sed -n "s/^$k=\([^ #]*\).*/\1/p" $hw | tr -d '\r' | tail -n1)
        [ -n "$v" ] && log "hw:   $k=$v"
    done

    # Автоприменение PTZ-хода (единственный точный маппинг).
    pan=$(sed -n 's/^max_ptz_horizontal_step=\([0-9]*\).*/\1/p' $hw | tail -n1)
    tilt=$(sed -n 's/^max_ptz_vertical_step=\([0-9]*\).*/\1/p' $hw | tail -n1)
    umount $mnt 2>/dev/null

    local vc=$CUSTOM/app/vrec.conf
    [ -f $vc ] || : > $vc
    hw_apply() {    # hw_apply <ключ> <значение> <мин> <макс>: дописать в vrec.conf, если ключа там ещё нет
        local key=$1 val=$2 lo=$3 hi=$4
        [ -n "$val" ] || return 0
        [ "$val" -ge "$lo" ] 2>/dev/null && [ "$val" -le "$hi" ] 2>/dev/null || {
            log "hw: $key=$val вне $lo..$hi — не применяю"; return 0; }
        if grep -q "^[[:space:]]*$key=" $vc 2>/dev/null; then
            log "hw: $key уже задан в vrec.conf — заводское ($val) не навязываю"
        else
            echo "$key=$val" >> $vc && log "hw: применил $key=$val (из заводского hw.conf)"
        fi
    }
    hw_apply ptz_pan_steps  "$pan"  100 8000
    # Заводские 1200 больше настоящего хода: упор на ~1115 (замер 2026-12-29), за ним счёт шагов сбивается.
    [ "$tilt" = 1200 ] && tilt=1100
    hw_apply ptz_tilt_steps "$tilt"  50 8000
    return 0
}

local_late() {
    # Определение типа камеры (заводской hw.conf) — до запуска приложения в start.sh.
    hw_detect

    # Диагностика на карту: шелла на камере может не быть, данные смотрим на ПК.
    # Состав — под это железо (модули Fullhan, ARC-сопроцессор, сенсор cv2003, моторы).
    {
        # uptime — builtin read, а не cut: в стоковом busybox cut/tr/head нет (проверено на
        # живой камере). Здесь свой busybox уже стоит, но diag должен писаться и без него.
        read _up _rest < /proc/uptime 2>/dev/null
        echo "== $(date) uptime $_up"
        echo "== /proc/cmdline";  cat /proc/cmdline
        echo "== /proc/mtd";      cat /proc/mtd
        echo "== /proc/mounts";   cat /proc/mounts
        echo "== free";           free
        echo "== lsmod";          lsmod
        echo "== /dev (media)";   ls -l /dev/vmm_userdev /dev/rtxbus /dev/media_process \
                                        /dev/isp /dev/enc /dev/jpeg /dev/nna /dev/bgm \
                                        /dev/motor-0 /dev/motor-1 2>&1
        echo "== mmz";            cat /proc/mmz 2>&1
        echo "== chip";           cat /proc/driver/isp 2>&1 | head -n 20
        echo "== dmesg sensor";   dmesg | grep -iE "sensor|cv2003|i2c|mipi|isp"
        echo "== dmesg arc";      dmesg | grep -iE "xbus|arc|rtthread"
        echo "== eth0";           echo "carrier: $(cat /sys/class/net/eth0/carrier 2>&1)"
                                  ifconfig eth0 2>&1; route -n 2>&1; cat /etc/resolv.conf 2>&1
        # iwconfig, fuser, head и id в стоковом busybox отсутствуют — идут из своего
        # bin/busybox; без него эти строки скажут "not found", а остальной diag останется.
        # Проверено на живой камере: без своего busybox деградируют ровно 5 строк из 18 разделов.
        echo "== wifi";           ifconfig wlan0 2>&1; iwconfig wlan0 2>&1
        echo "== listeners";      netstat -lnp 2>&1
        echo "== /etc users";     ls -la /etc/passwd /etc/shadow /etc/group; id
                                  grep -E ' / | /etc' /proc/mounts
        echo "== /tmp/bin";       ls -la /tmp/bin 2>&1 | head -n 20
        echo "== watchdog";       ls -l /dev/watchdog 2>&1; fuser /dev/watchdog 2>&1
        echo "== processes";      ps
    } > $CUSTOM/diag.txt 2>&1
    log "diag written to $CUSTOM/diag.txt"

    # ---------- раздел записей: mmcblk0p2 → /mnt/rec ----------
    # Карта размечена custom/tools/mksd.sh на два раздела FAT32: p1 (CAMSYS, 1 ГиБ) —
    # система, её смонтировала точка входа; p2 (CAMREC, остаток) — видео и фото.
    # Почему раздельно: запись идёт постоянно и рвёт ФС при пропаже питания, а чинить
    # 116 ГБ долго — системное хозяйство на p1 этим не рискует.
    #
    # Монтируем в фоне: проверка ФС на такой карте идёт минутами, а держать из-за неё
    # старт приложения незачем. Пока раздел не готов, /tmp/rec.ready нет — приложение
    # (core.h: REC_READY) просто не пишет, а не пишет мимо, в корень rootfs.
    # Без p2 (старая разметка одним разделом) — откат на каталог внутри p1, чтобы камера
    # осталась рабочей; места там мало, поэтому об этом явно сказано в логе.
    REC_DEV=/dev/mmcblk0p2
    REC_DIR=/mnt/rec

    # Страница берёт записи и миниатюры статикой /rec/... (www/index.html: recUrl): busybox httpd отдаёт
    # файлы с Range. Для этого раздел виден и в корне сайта. Без этого архив пуст на вид, хотя файлы есть.
    rec_www() {
        _www=$CUSTOM/app/www/rec
        [ -d $CUSTOM/app/www ] || return 0
        grep -q " $_www " /proc/mounts && return 0
        mkdir -p $_www && mount -o bind $REC_DIR $_www || log "rec: bind $REC_DIR на $_www FAILED"
    }

    rec_mount() {
        rm -f /tmp/rec.ready
        # fsck.fat в стоковом busybox нет, в своём он тоже не собран (сборка требует
        # dosfstools, не applet). Поэтому ФС не чинится: монтируем как есть, а ядро
        # при ошибках само перемонтирует в ro (errors=remount-ro). Если после аварийных
        # отключений раздел начнёт уходить в ro — чинить на ПК (fsck.vfat -a) или
        # добавить dosfstools в сборку.
        mkdir -p $REC_DIR
        if mount -t vfat -o noatime,nodiratime,errors=remount-ro $REC_DEV $REC_DIR; then
            mkdir -p $REC_DIR/video $REC_DIR/photo
            echo $REC_DIR > /tmp/rec.ready
            rec_www
            logger -t rec "$REC_DEV mounted on $REC_DIR, free $(df -h $REC_DIR | awk 'NR==2{print $4}')" 2>/dev/null
            log "rec: $REC_DEV на $REC_DIR, free $(df -h $REC_DIR | awk 'NR==2{print $4}')"
        else
            log "rec: mount $REC_DEV FAILED — записи писать некуда"
        fi
    }

    if [ -b $REC_DEV ]; then
        if grep -q "^$REC_DEV " /proc/mounts; then
            # Уже смонтирован (повторный запуск start.sh) — только отдать путь.
            mkdir -p $REC_DIR/video $REC_DIR/photo 2>/dev/null
            echo $REC_DIR > /tmp/rec.ready
            rec_www
            log "rec: $REC_DEV уже смонтирован на $REC_DIR"
        else
            rec_mount > /dev/null 2>&1 &
            log "rec: монтирую $REC_DEV на $REC_DIR в фоне"
        fi
    else
        # Карта с одним разделом: держим совместимость со старой разметкой.
        REC_DIR=$CUSTOM/app/vrec
        if mkdir -p $REC_DIR/video $REC_DIR/photo 2>/dev/null; then
            echo $REC_DIR > /tmp/rec.ready
            rec_www
            log "rec: нет $REC_DEV — пишем в $REC_DIR на системный раздел (мало места; разметьте карту custom/tools/mksd.sh)"
        else
            log "rec: не создать $REC_DIR — записи писать некуда"
        fi
    fi

    return 0
}
