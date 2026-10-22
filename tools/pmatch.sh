#!/bin/bash
# pmatch.sh [-k [-СИГНАЛ]] ШАБЛОН — процессы хоста, у которых полная командная строка содержит
# ШАБЛОН (расширенное регулярное выражение, как pgrep -f), без самого pmatch.sh и всех его предков
# (вызывающей оболочки: в её строке тоже есть шаблон — pkill -f убивал её, код 144).
#   pmatch.sh 'Xvfb :80 '         — список: PID и командная строка
#   pmatch.sh -k 'srclient -n 08' — послать SIGTERM; -k -9 — другой сигнал
# Код возврата: 0 — найдено, 1 — нет.
kill_sig=
if [ "$1" = -k ]; then
    kill_sig=-TERM; shift
    case $1 in -*) kill_sig=$1; shift ;; esac
fi
[ $# -eq 1 ] || { sed -n '2,7p' "$0"; exit 2; }

# себя и предков не трогаем
skip=" "
p=$$
while [ -n "$p" ] && [ "$p" -gt 1 ]; do
    skip="$skip$p "
    p=$(awk '{print $4}' /proc/$p/stat 2>/dev/null)
done

found=1
for pid in $(pgrep -f -- "$1"); do
    case $skip in *" $pid "*) continue ;; esac
    args=$(tr '\0' ' ' < /proc/$pid/cmdline 2>/dev/null) || continue
    [ -n "$args" ] || continue
    found=0
    if [ -n "$kill_sig" ]; then
        kill "$kill_sig" "$pid" && echo "killed $pid: $args"
    else
        echo "$pid $args"
    fi
done
exit $found
