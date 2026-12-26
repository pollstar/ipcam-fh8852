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

# ---------- до сети ----------
local_early() {
    seed_random

    # debugfs: счётчики и буферы медиа-подсистемы (/sys/kernel/debug/...) — пригодится
    # при отладке видеотракта (этап 4.3). Стоковый /bin/mount умеет debugfs.
    grep -q " /sys/kernel/debug " /proc/mounts \
        || mount -t debugfs none /sys/kernel/debug 2>/dev/null \
        || log "debugfs mount FAILED"

    # bgm.ko — аппаратное моделирование фона для детекции движения (board.mk: FEAT_MOTION=1).
    # Стоковый load_driver.sh его НЕ грузит, хотя ipcam его ищет и без него просто работает
    # без аппаратной детекции (README → «Назначение и параметры»). Грузим сами.
    # Модуль лежит в appfs, который к этому моменту уже смонтирован стоковым rcS
    # (mount -t squashfs /dev/mtdblock2 /usr/app), и зависит от media_process — его
    # load_driver.sh грузит до хука, то есть порядок уже верный.
    # insmod с абсолютным путём: стоковый скрипт делает cd в этот каталог, мы — нет.
    if [ ! -c /dev/bgm ] && [ -f /usr/app/driver/bgm.ko ]; then
        if insmod /usr/app/driver/bgm.ko 2>/dev/null; then
            log "bgm.ko loaded"
        else
            log "insmod bgm.ko FAILED (детекция движения пойдёт без аппаратного BGM)"
        fi
    fi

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
    # аутентификации на UDP 6789, сокет на 0.0.0.0 (README → «system_wapper»). Стоковый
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
local_late() {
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
            log "rec: нет $REC_DEV — пишем в $REC_DIR на системный раздел (мало места; разметьте карту custom/tools/mksd.sh)"
        else
            log "rec: не создать $REC_DIR — записи писать некуда"
        fi
    fi

    return 0
}
