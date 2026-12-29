#!/bin/sh
# Continuous recording of the camera console into a file.
# Needed when the kernel crashes: the panic goes only to the UART, it is not visible over the network.
#
#   custom/tools/uart_log.sh start [file]  — start recording in the background
#   custom/tools/uart_log.sh stop          — stop
#   custom/tools/uart_log.sh tail [lines]  — show the tail of the recording
set -eu

PORT=${UART_PORT:-/dev/ttyUSB0}
BAUD=${UART_BAUD:-115200}
LOG=${UART_LOG:-/tmp/claude-1000/s/682448787136/scratchpad/uart.log}
PIDFILE=/tmp/claude-1000/s/682448787136/scratchpad/uart_log.pid

case "${1:-}" in
start)
	if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; then
		echo "already recording, pid $(cat "$PIDFILE"), file $LOG"
		exit 0
	fi
	stty -F "$PORT" "$BAUD" raw -echo
	# The log is NOT overwritten: it may hold the trace of a past crash,
	# and capturing it again costs one more power cycle. The start of a session
	# is marked, so that it is visible where the previous recording ends.
	printf '\n===== recording started %s =====\n' "$(date '+%F %T')" >> "$LOG"
	setsid sh -c "cat '$PORT' >> '$LOG'" < /dev/null > /dev/null 2>&1 &
	echo $! > "$PIDFILE"
	# fully detached: otherwise the calling shell waits for the streams to close
	echo "recording $PORT -> $LOG (pid $(cat "$PIDFILE"))"
	;;
stop)
	if [ -f "$PIDFILE" ]; then
		kill "$(cat "$PIDFILE")" 2>/dev/null || true
		rm -f "$PIDFILE"
		echo "recording stopped"
	else
		echo "was not recording"
	fi
	;;
tail)
	tail -n "${2:-40}" "$LOG"
	;;
*)
	echo "usage: $0 {start|stop|tail [lines]}" >&2
	exit 2
	;;
esac
