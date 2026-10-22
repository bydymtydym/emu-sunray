#!/bin/sh
# srclient-launch.sh — start the software Sun Ray client (srclient.c) on the host against the test
# terminal server (terminal network on bridge term_test). Builds the client if the source is
# newer. Sound goes to paplay. Log: $XDG_RUNTIME_DIR/srclient.log.
#   SR_SERVER — server (default 192.168.0.1), SR_SN — terminal "MAC" (default 080020fe00a0),
#   SR_CARD — smart card TYPE.ID (default MicroPayflex.0000beef00000002 — virtual card of user2 on
#   the test server), not inserted: Ctrl+Alt+Shift+C in the window inserts/removes it;
#   SR_CARD_IN=1 — inserted at start. The card is emulated (ATR + APDU: the server reads its ID as
#   from a real one); SR_CARD_EMUL=0 — the token is stated to the server directly.
#   USB: flash drives plugged into the host while the window is open go to the session (srusb.c; needs
#   usbfs access — root via sudo -n); SR_USB=0 — off, SR_USB_OPT — more srusb options (-a: also
#   the drives present at the start, -d SPEC)
SRC_DIR=$(cd "$(dirname "$0")" && pwd)
BIN_DIR=$SRC_DIR/../../build/srss-client/bin
BIN=$BIN_DIR/srclient
USB=$BIN_DIR/srusb
SERVER=${SR_SERVER:-192.168.0.1}
SN=${SR_SN:-080020fe00a0}
LOG=${XDG_RUNTIME_DIR:-/tmp}/srclient.log

msg() {
    zenity --error --title="Sun Ray" --text="$1" 2>/dev/null || xmessage -center "$1"
}

if [ ! -x "$BIN" ] || [ "$SRC_DIR/srclient.c" -nt "$BIN" ]; then
    mkdir -p "$BIN_DIR"
    if ! cc -O2 -o "$BIN" "$SRC_DIR/srclient.c" -lX11 2>"$LOG"; then
        msg "srclient build failed, see $LOG"; exit 1
    fi
fi
if [ "$SR_USB" != 0 ] && { [ ! -x "$USB" ] || [ "$SRC_DIR/srusb.c" -nt "$USB" ]; }; then
    cc -O2 -o "$USB" "$SRC_DIR/srusb.c" 2>>"$LOG" || { echo "srusb build failed" >>"$LOG"; SR_USB=0; }
fi
# the terminal network must be reached directly (an address of 192.168.0.0/20 on term_test,
# outside the SRSS DHCP range: sudo ip addr add 192.168.14.250/20 dev term_test)
if ip route get "$SERVER" 2>/dev/null | grep -q ' via '; then
    msg "No direct route to $SERVER (terminal network).
Run: sudo ip addr add 192.168.14.250/20 dev term_test"
    exit 1
fi

CARD=${SR_CARD:-MicroPayflex.0000beef00000002}
[ "$SR_CARD_IN" = 1 ] && CO=-c || CO=-C
EMUL=-e
[ "$SR_CARD_EMUL" = 0 ] && EMUL=
echo "=== $(date) srclient -n $SN $CO $CARD $EMUL $SERVER" >>"$LOG"
USBPID=
if [ "$SR_USB" != 0 ]; then
    SUDO=
    sudo -n true 2>/dev/null && SUDO="sudo -n"
    $SUDO "$USB" -n "$SN" $SR_USB_OPT "$SERVER" 2>>"$LOG" &
    USBPID=$!
fi
"$BIN" -n "$SN" $CO "$CARD" $EMUL -a /dev/stdout "$SERVER" 2>>"$LOG" |
    paplay --raw --format=s16le --rate=48000 --channels=2 --latency-msec=80 2>>"$LOG"
# srusb: the drives are announced as removed and given back to the host
[ -n "$USBPID" ] && kill "$USBPID" 2>/dev/null && wait "$USBPID"
