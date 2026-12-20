#!/bin/sh
# Кастомный хук автозапуска (config/init), вызывается из /usr/app/run.sh
# перед debug-exit. Правится в записываемом разделе config без перепрошивки.

# 1) Пароль root для telnet: подменить хеш root в /etc/shadow (initramfs в RAM).
if [ -f /etc/shadow ]; then
    cp /etc/shadow /tmp/shadow.orig 2>/dev/null
    awk -F: 'BEGIN{OFS=":"} $1=="root"{$2="$6$SALT$<СГЕНЕРИРОВАННЫЙ_ХЕШ_ПАРОЛЯ>"} {print}' /etc/shadow > /tmp/shadow.new && cp /tmp/shadow.new /etc/shadow
fi

# 1b) ВРЕМЕННАЯ МЕРА (до этапа 4): убить вендорский бэкдор system_wapper —
#     UDP 6789 на 0.0.0.0, RCE от root без аутентификации. run.sh запускает его
#     до хука. Полностью уйдёт, когда заменим стоковый run.sh своим.
for p in /proc/[0-9]*; do
    c=$(cat $p/cmdline 2>/dev/null)
    case "$c" in *system_wapper*) kill ${p##*/} 2>/dev/null ;; esac
done

# 2) Перезапустить telnetd (стартует в run.sh ДО хука), чтобы подхватил shadow.
for p in /proc/[0-9]*; do
    c=$(cat $p/cmdline 2>/dev/null)
    case "$c" in *telnetd*) kill ${p##*/} 2>/dev/null ;; esac
done
sleep 1
telnetd -p 2360 &

# 3) --- Место для реального кода пользователя ---
#    /tmp/etc/config/myapp &

exit 0
