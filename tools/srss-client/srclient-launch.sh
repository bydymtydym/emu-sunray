#!/bin/sh
# srclient-launch.sh — start the software Sun Ray client (srclient.c) on the host against the test
# terminal server (the emulator stand; terminal network 192.168.31.0/24 on bridge term_test). Builds the client if the source is
# newer. Sound goes to paplay. Log: $XDG_RUNTIME_DIR/srclient.log.
#   SR_SERVER — server (default 192.168.31.1), SR_SN — terminal "MAC" (12 hex; by default made from
#   this host and the terminal network of the server: one per network, shown in the status bar),
#   SR_CARD — smart card TYPE.ID (default none: cards are chosen in the window, menu Cards, the
#   list is ~/.config/srclient/cards.tsv), not inserted: Ctrl+Alt+Shift+C in the window
#   inserts/removes it (also the last card chosen in the menu); SR_CARD_IN=1 — inserted at start. The card is emulated (ATR + APDU: the server reads its ID as
#   from a real one); SR_CARD_EMUL=0 — the token is stated to the server directly.
#   The window runs srusb (USB drives of the host -> the session; usbfs access: udev rule
#   70-srusb.rules, no root); SR_USB=0 — off. Debug channel: srctl.py ($XDG_RUNTIME_DIR/srclient.ctl)
#   SR_DESKTOP=N — open the window on virtual desktop N (1..); SR_USB_PORT — TCP port of srusb
#   (default 7777; another client on this host needs another one); SR_SERIAL — the serial port of the
#   terminal: a tty of this host (/dev/ttyUSB0) or pty[:LINK] (srser.c)
SRC_DIR=$(cd "$(dirname "$0")" && pwd)
BIN_DIR=$SRC_DIR/../../build/srss-client/bin
BIN=$BIN_DIR/srclient
USB=$BIN_DIR/srusb
SERVER=${SR_SERVER:-192.168.31.1}
SN=${SR_SN:+-n $SR_SN}
LOG=${XDG_RUNTIME_DIR:-/tmp}/srclient.log
export SR_DOC_DIR=$SRC_DIR/doc                 # the DTU codes page (menu "?", the status bar code)

msg() {
    zenity --error --title="Sun Ray" --text="$1" 2>/dev/null || xmessage -center "$1"
}

if [ ! -x "$BIN" ] || [ "$SRC_DIR/srclient.c" -nt "$BIN" ] || [ "$SRC_DIR/srui.c" -nt "$BIN" ] || [ "$SRC_DIR/srpcsc.c" -nt "$BIN" ] || [ "$SRC_DIR/sri18n.c" -nt "$BIN" ] || [ "$SRC_DIR/srdrv.c" -nt "$BIN" ] || [ "$SRC_DIR/srsv.c" -nt "$BIN" ] ||
   [ -n "$(find "$SRC_DIR/icons" -newer "$BIN" -name '*.xpm' 2>/dev/null)" ]; then
    mkdir -p "$BIN_DIR"
    if ! cc -O2 -o "$BIN" "$SRC_DIR/srclient.c" $(pkg-config --cflags --libs xft) -lX11 2>"$LOG"; then
        msg "srclient build failed, see $LOG"; exit 1
    fi
fi
# translations: po/LANG.po -> share/locale/LANG/LC_MESSAGES/srclient.mo (srclient finds it by its path);
# no msgfmt — the window is in English
for po in "$SRC_DIR"/po/*.po; do
    [ -f "$po" ] || continue
    mo=$BIN_DIR/../share/locale/$(basename "$po" .po)/LC_MESSAGES/srclient.mo
    if [ ! -f "$mo" ] || [ "$po" -nt "$mo" ]; then
        mkdir -p "$(dirname "$mo")" && msgfmt -c -o "$mo" "$po" 2>>"$LOG" || echo "msgfmt $po failed" >>"$LOG"
    fi
done
if [ "$SR_USB" != 0 ] && { [ ! -x "$USB" ] || [ "$SRC_DIR/srusb.c" -nt "$USB" ] || [ "$SRC_DIR/vdisk.c" -nt "$USB" ] || [ "$SRC_DIR/srser.c" -nt "$USB" ]; }; then
    cc -O2 -o "$USB" "$SRC_DIR/srusb.c" 2>>"$LOG" || { echo "srusb build failed" >>"$LOG"; SR_USB=0; }
fi
# the terminal network must be reached directly (an address of the server's terminal network
# on this host)
if ip route get "$SERVER" 2>/dev/null | grep -q ' via '; then
    msg "No direct route to $SERVER (terminal network).
Add an address of the terminal network to this host."
    exit 1
fi

CO=
if [ -n "$SR_CARD" ]; then [ "$SR_CARD_IN" = 1 ] && CO="-c $SR_CARD" || CO="-C $SR_CARD"; fi
EMUL=-e
[ "$SR_CARD_EMUL" = 0 ] && EMUL=
echo "=== $(date) srclient $SN $CO $EMUL $SERVER" >>"$LOG"
"$BIN" $SN $CO $EMUL -D "${XDG_RUNTIME_DIR:-/tmp}/srclient.ctl" -a /dev/stdout "$SERVER" 2>>"$LOG" |
    paplay --raw --format=s16le --rate=48000 --channels=2 --latency-msec=80 2>>"$LOG"
