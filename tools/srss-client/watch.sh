#!/bin/bash
# watch.sh [-s SOCKET] [-c ШАБЛОН] [-u ШАБЛОН] [ЖУРНАЛ] — наблюдатель на время тестов эмулятора (docs/srss-client/test-plan.md
# п. 0.2): раз в секунду — живы ли srclient и srusb, отвечает ли окно (srctl state за 2 с); новые
# строки журнала с ошибками; зависание (нет ответа 10 с) — стеки gdb. Пишет в stdout со временем.
#   SOCKET — канал отладки ($XDG_RUNTIME_DIR/srclient.ctl), ЖУРНАЛ — $XDG_RUNTIME_DIR/srclient.log;
#   -c, -u — процессы клиента и srusb для pmatch (по умолчанию «bin/srclient», «srusb -c»; у
#   тестового клиента рядом с основным — свои: «srclient-asan», «srusb -c -n SN»)
set -u
HERE=$(cd "$(dirname "$0")" && pwd); TOP=$(cd "$HERE/../.." && pwd)
SOCK=${XDG_RUNTIME_DIR:-/tmp}/srclient.ctl; CP="bin/srclient"; UP="srusb -c"
while [ $# -gt 1 ]; do
    case $1 in -s) SOCK=$2 ;; -c) CP=$2 ;; -u) UP=$2 ;; *) break ;; esac; shift 2
done
LOG=${1:-${XDG_RUNTIME_DIR:-/tmp}/srclient.log}
ts() { date +%T; }
pids() { "$TOP/tools/pmatch.sh" "$1" 2>/dev/null | awk '{print $1}' | head -1; }
last_ok=$(date +%s); hung=0; pc=""; pu=""
tail -n0 -F "$LOG" 2>/dev/null | grep --line-buffered -E 'ERROR|WARNING|AddressSanitizer|runtime error|lost packets|killed|signal|not served|failed|cannot' | sed -u "s/^/LOG: /" &
TP=$!; trap 'kill $TP 2>/dev/null' EXIT
while sleep 1; do
    c=$(pids "$CP"); u=$(pids "$UP")
    [ "$c" != "$pc" ] && echo "$(ts) srclient pid ${c:-GONE}"; pc=$c
    [ "$u" != "$pu" ] && echo "$(ts) srusb pid ${u:-GONE}"; pu=$u
    [ -n "$c" ] || continue
    if timeout 2 python3 "$HERE/srctl.py" -s "$SOCK" state > /dev/null 2>&1; then last_ok=$(date +%s); hung=0
    elif [ $(( $(date +%s) - last_ok )) -ge 10 ] && [ $hung = 0 ]; then
        hung=1; echo "$(ts) HANG: no answer for 10 s, stacks:"
        gdb -batch -p "$c" -ex "thread apply all bt" 2>/dev/null | grep -E '^#|^Thread' | head -40
    fi
done
