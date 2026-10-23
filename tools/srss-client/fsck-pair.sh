#!/bin/bash
# fsck-pair.sh КАТАЛОГ СЕРВЕР_ПУТЬ [IP] — сверка каталога хоста, переданного как флешка (srusb vdisk.c),
# с тем, что видит сервер: cksum и размер каждого файла (только в покое: значок не мигает).
#   СЕРВЕР_ПУТЬ — точка монтирования: /rmdisk/root/МЕТКА (root, глобальная зона) или
#   /zone/level0/root/rmdisk/ПОЛЬЗОВАТЕЛЬ/МЕТКА. IP — по умолчанию 10.0.0.34; пароль root — root.
# Вывод: «OK N files» или различия (diff); код 0 — совпало, 1 — нет, 2 — ошибка.
# Символические ссылки на хосте не сравниваются (на сервере — файлы).
set -u
[ $# -ge 2 ] || { sed -n '2,7p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
DIR=$1; SP=$2; IP=${3:-10.0.0.34}
TOP=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
(cd "$DIR" && find . -type f ! -name '.srusb-*' -print0 | sort -z |
    while IFS= read -r -d '' f; do printf '%s %s\n' "$(cksum < "$f" | awk '{print $1, $2}')" "$f"; done) > "$T/h"
timeout 600 expect "$TOP/tools/telnet.exp" "$IP" root \
    "cd '$SP' && find . -type f | sort | while read f; do s=\`cksum < \"\$f\"\`; echo \"@@ \$s \$f\"; done" \
    > "$T/raw" 2>&1 || { echo "fsck-pair: telnet failed"; exit 2; }
tr -d '\r' < "$T/raw" | sed -n 's/^@@ //p' | awk '{c=$1; s=$2; $1=$2=""; sub(/^  /, ""); print c, s, $0}' > "$T/s"
LC_ALL=C sort -k3 "$T/h" -o "$T/h"; LC_ALL=C sort -k3 "$T/s" -o "$T/s"
if diff "$T/h" "$T/s" > "$T/d"; then echo "OK $(wc -l < "$T/h") files"; exit 0; fi
echo "DIFFERS (< host, > server):"; head -40 "$T/d"; exit 1
