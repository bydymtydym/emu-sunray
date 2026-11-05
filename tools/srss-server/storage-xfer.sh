#!/bin/sh
# storage-xfer.sh — ускорение USB-накопителей Sun Ray Server Software 4.0: utstoraged передаёт
# ввод-вывод командами SCSI до 56 КБ вместо 2 КБ (в 2,4 раза быстрее; docs/STORAGE.md).
#
#   storage-xfer.sh [-r] status|apply|revert [ФАЙЛ]
#     status  — исходный (2 КБ), с правкой или неизвестный (код 0 / 0 / 2)
#     apply   — правка; оригинал — ФАЙЛ.before-xfer (один раз), замена переименованием
#     revert  — вернуть ФАЙЛ.before-xfer
#     -r      — после apply/revert перезапустить службу (/etc/init.d/utstorage stop; start;
#               накопители в сеансах при этом отключаются). Имя скрипта — без «utstoraged»: stop
#               делает pkill utstoraged (по имени процесса) и убил бы и его
#   ФАЙЛ — по умолчанию /opt/SUNWut/lib/utstoraged (можно и копию на другой машине).
#
# Что меняется: в uts_get_media_params буфер команды LUN = max(размер блока, 0x800) — от него
# uts_do_rw режет запрос ядра (до maxphys) на команды SCSI. Каждая команда — три обмена с
# терминалом (CBW, данные, CSW), каждый ждёт ответа; сами данные терминалу и так идут
# сообщениями по 2 КБ (ut_bulk_send/ut_bulk_receive — предел DTU), это не меняется.
# Константа 0x800 -> 0x10000 в команде sub $0x800,%eax; место ищется по образцу (не по смещению):
#   2d 00 08 00 00  0f 97 c1  0f b6 c9  49  23 c1  2b d0  89 56 08
#   sub $0x800,%eax; seta %cl; movzbl %cl,%ecx; dec %ecx; and %ecx,%eax; sub %eax,%edx; mov %edx,0x8(%esi)
# Образец должен встретиться ровно один раз, иначе файл не трогается.
# Bourne /bin/sh; od, dd; nawk (Solaris) или awk.

PATH=/usr/bin:/bin:/usr/sbin:/sbin; export PATH
LC_ALL=C; export LC_ALL
TAIL="0f97c10fb6c94923c12bd0895608"
OLD="2d00080000$TAIL"; NEW="2d00000100$TAIL"
AWK=awk; [ -x /usr/bin/nawk ] && AWK=/usr/bin/nawk
case "`uname -s`" in SunOS) SEEK=oseek ;; *) SEEK=seek ;; esac

RS=""
[ "$1" = -r ] && { RS=yes; shift; }
CMD=$1; F=${2:-/opt/SUNWut/lib/utstoraged}
die() { echo "storage-xfer: $*" >&2; exit 1; }
[ -f "$F" ] || die "no $F"

# смещения образца P (hex) в файле, через пробел: по строкам od (16 байт), с хвостом прежней
# строки — образец на стыке строк тоже находится
find_at() {
    od -An -v -tx1 "$1" | $AWK -v p="$2" '
        BEGIN { pl = length(p) }
        { l = ""; for (i = 1; i <= NF; i++) l = l $i
          s = c l; sb = base - length(c); from = 1
          while ((k = index(substr(s, from), p)) > 0) {
              pos = sb + from + k - 2
              if (pos % 2 == 0 && !(pos in seen)) { seen[pos] = 1; r = r (r == "" ? "" : " ") pos / 2 }
              from += k
          }
          base += length(l)
          c = length(s) > pl - 1 ? substr(s, length(s) - pl + 2) : s }
        END { print r }'
}
state() {
    o=`find_at "$F" "$OLD"`; n=`find_at "$F" "$NEW"`
    if [ -n "$o" ] && [ -z "$n" ] && [ "`echo $o | wc -w`" -eq 1 ]; then ST=orig; AT=$o
    elif [ -n "$n" ] && [ -z "$o" ] && [ "`echo $n | wc -w`" -eq 1 ]; then ST=patched; AT=$n
    else ST=unknown; AT=""; fi
}
restart() {
    [ -n "$RS" ] || { echo "storage-xfer: restart the service to take effect: /etc/init.d/utstorage stop; /etc/init.d/utstorage start"; return; }
    /etc/init.d/utstorage stop; sleep 2; /etc/init.d/utstorage start
}

state
case "$CMD" in
status)
    case $ST in
        orig)    echo "$F: original (2 KB per SCSI command), pattern at $AT" ;;
        patched) echo "$F: patched (up to 56 KB per SCSI command), pattern at $AT" ;;
        *)       echo "$F: unknown version (pattern not found once)"; exit 2 ;;
    esac ;;
apply)
    [ $ST = patched ] && { echo "$F: patched already"; exit 0; }
    [ $ST = orig ] || die "$F: unknown version (pattern not found once) - not patched"
    T=$F.xfer-tmp
    cp -p "$F" "$T" || die "cp $F"
    # 4 байта константы: сразу за кодом команды 2d
    printf '\000\000\001\000' | dd of="$T" bs=1 $SEEK=`expr $AT + 1` conv=notrunc 2>/dev/null || { rm -f "$T"; die "dd"; }
    F0=$F; F=$T; state; F=$F0
    [ $ST = patched ] || { rm -f "$T"; die "check after the change failed - not patched"; }
    [ -f "$F.before-xfer" ] || cp -p "$F" "$F.before-xfer"
    mv "$T" "$F" || die "mv"
    echo "$F: patched (original: $F.before-xfer)"
    restart ;;
revert)
    [ -f "$F.before-xfer" ] || die "no $F.before-xfer"
    cp -p "$F.before-xfer" "$F.xfer-tmp" && mv "$F.xfer-tmp" "$F" || die "cp/mv"
    echo "$F: original back"
    restart ;;
*)
    sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac
exit 0
