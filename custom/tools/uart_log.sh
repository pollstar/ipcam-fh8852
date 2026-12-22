#!/bin/sh
# Непрерывная запись консоли камеры в файл.
# Нужен, когда ядро падает: паника идёт только в UART, по сети её не видно.
#
#   custom/tools/uart_log.sh start [файл]  — начать запись в фоне
#   custom/tools/uart_log.sh stop          — остановить
#   custom/tools/uart_log.sh tail [строк]  — показать хвост записи
set -eu

PORT=${UART_PORT:-/dev/ttyUSB0}
BAUD=${UART_BAUD:-115200}
LOG=${UART_LOG:-/tmp/claude-1000/s/682448787136/scratchpad/uart.log}
PIDFILE=/tmp/claude-1000/s/682448787136/scratchpad/uart_log.pid

case "${1:-}" in
start)
	if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; then
		echo "уже пишется, pid $(cat "$PIDFILE"), файл $LOG"
		exit 0
	fi
	stty -F "$PORT" "$BAUD" raw -echo
	# Журнал НЕ затираем: в нём может лежать трассировка прошлого падения,
	# а снять её заново стоит ещё одного снятия питания. Начало сеанса
	# помечаем, чтобы было видно, где кончается прошлая запись.
	printf '\n===== запись начата %s =====\n' "$(date '+%F %T')" >> "$LOG"
	setsid sh -c "cat '$PORT' >> '$LOG'" < /dev/null > /dev/null 2>&1 &
	echo $! > "$PIDFILE"
	# отвязались полностью: иначе вызывающий shell ждёт закрытия потоков
	echo "пишу $PORT -> $LOG (pid $(cat "$PIDFILE"))"
	;;
stop)
	if [ -f "$PIDFILE" ]; then
		kill "$(cat "$PIDFILE")" 2>/dev/null || true
		rm -f "$PIDFILE"
		echo "запись остановлена"
	else
		echo "запись не велась"
	fi
	;;
tail)
	tail -n "${2:-40}" "$LOG"
	;;
*)
	echo "использование: $0 {start|stop|tail [строк]}" >&2
	exit 2
	;;
esac
