#!/bin/sh
# Точка входа этой камеры → /tmp/etc/config/init (раздел config, jffs2).
# Вызывается из /usr/app/run.sh пересобранного appfs перед debug-exit:
#     if [ -x ${configdir}/init ] ; then ${configdir}/init & fi
# Правится в записываемом разделе config без перепрошивки.
#
# Задача точки входа ровно одна: смонтировать карту и запустить с неё
# ipcam-core/runtime/start.sh в фоне, перенаправив вывод в файл. Вся логика запуска —
# в start.sh (общая) и start.local.sh (платформенная); сюда она не переезжает,
# потому что этот файл живёт во флеше и правится тяжелее всего.
# Граница — ipcam-core/doc/runtime.md → «Точка входа».
#
# ПУТЬ ОТКАТА БЕЗ ПАЯЛЬНИКА. У V851SE откат — вынуть карту (без неё грузится сток).
# Здесь хук врезан в appfs и выполняется всегда, поэтому отката «вынуть карту» нет
# в том же смысле: без карты start.sh просто не найдётся. Отказов предусмотрено три,
# от мягкого к жёсткому:
#   1) <карта>/custom/disable — файл-флаг: карта на месте, своё окружение не стартует;
#   2) нет карты / не монтируется / нет start.sh — выходим молча, камера доходит
#      до стокового debug-exit (а с ним до telnet), как будто хука нет;
#   3) ${configdir}/init убрать или снять +x — хук перестаёт вызываться совсем
#      (правится по telnet, перепрошивка не нужна).
# Во всех трёх случаях стоковый run.sh продолжается штатно: ipcam не стартует (debug),
# сеть и telnetd:2360 подняты до хука — то есть камера остаётся доступной.
#
# Этот файл НИЧЕГО не делает с паролями и system_wapper: и то и другое — временные меры,
# которые ушли отсюда в start.sh (пользователи из etc/passwd.add + dropbear) и в
# start.local.sh (вендорские процессы). Закрытие вендорских дыр целиком — этап 4.4.

CUSTOM_DIR=custom                      # каталог своего хозяйства на карте
SD_DEV=/dev/mmcblk0p1                  # карта: один раздел FAT32 (README → подготовка карты)
SD_MNT=/mnt/sdcard                     # куда монтируем (board.mk: пути вида /mnt/sdcard/custom)
LOG=/tmp/custom.log

# Сообщения — в UART: stdout хука уходит в никуда, консоль при отладке единственное, что видно.
# Отметка времени — через builtin read, а НЕ через `cut -d' ' -f1 /proc/uptime`: хук работает
# в стоковом окружении, до того как start.sh поставит свой busybox, а в стоковом нет ни cut,
# ни tr, ни head (проверено на живой камере — с cut в лог шло "[init ]" без времени).
say() {
    read _up _idle < /proc/uptime 2>/dev/null || _up=?
    msg="[init $_up] $*"
    [ -w /dev/console ] && echo "$msg" > /dev/console
    echo "$msg" >> $LOG 2>/dev/null
    return 0
}

# ---------- карта ----------
# Стоковый run.sh карту не монтирует вообще: у вендора это делал ipcam через system_wapper
# (mount -t vfat /dev/mmcblk0p1), а ipcam мы не запускаем. Поэтому монтируем сами.
# Узел появляется не мгновенно: mmc-ядро поднимает карту параллельно с run.sh.
if ! grep -q " $SD_MNT " /proc/mounts; then
    n=0
    while [ ! -b $SD_DEV ] && [ $n -lt 10 ]; do sleep 1; n=$((n+1)); done
    if [ ! -b $SD_DEV ]; then
        say "нет $SD_DEV, своё окружение не стартует (сток продолжается)"
        exit 0
    fi
    mkdir -p $SD_MNT
    # noatime: карта и так медленная, а записи идут постоянно.
    if ! mount -t vfat -o noatime,nodiratime $SD_DEV $SD_MNT 2>/dev/null; then
        say "mount $SD_DEV на $SD_MNT не удался, своё окружение не стартует"
        exit 0
    fi
    say "$SD_DEV смонтирован на $SD_MNT"
fi

CUSTOM=$SD_MNT/$CUSTOM_DIR

# ---------- путь отката ----------
# Файл-флаг рядом со своим хозяйством: карту вынимать не надо, своё не стартует.
# Создаётся с ПК (вынув карту) или по telnet: touch /mnt/sdcard/custom/disable
if [ -f $CUSTOM/disable ]; then
    say "есть $CUSTOM/disable — своё окружение выключено"
    exit 0
fi

if [ ! -f $CUSTOM/start.sh ]; then
    say "нет $CUSTOM/start.sh — нечего запускать (залейте custom/tools/deploy.sh)"
    exit 0
fi

# ---------- запуск ----------
# В фоне и с перенаправлением: run.sh ждать нас не должен, а stdout хука уходит в никуда.
# start.sh сам дублирует свои строки в /dev/console.
say "запускаю $CUSTOM/start.sh, лог $LOG"
sh $CUSTOM/start.sh >> $LOG 2>&1 &

exit 0
