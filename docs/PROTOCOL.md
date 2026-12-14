# Sun Ray protocol (SRSS 4.0) — as seen by the terminal

**English** | [Русский](PROTOCOL.ru.md)

The description is compiled from captured traffic of a real Sun Ray 3 (firmware 4.3) with an SRSS 4.0 server on
Solaris 10, from decompilation of the server programs (utauthd — Java, the Xsun module `ddxSUNWsunray.so.1`,
`libutmedia`, `utstoraged`), and verified with the emulator (`tools/srss-client`). Where a field has not been decoded,
it says so. Research progress, notes and experiments — `docs/srss-client/notes.md`.

Public descriptions of older versions: M. Kuhn <https://www.cl.cam.ac.uk/~mgk25/sunray/protocol.html>,
P. Evans <http://www.leonerd.org.uk/sunray/prot.ps> (firmware 1.x, 2003).

## Channels

| Channel | Who connects | What |
|---|---|---|
| UDP 224.101.101.101:7009 (multicast) | server broadcasts to everyone | server announcement: name, interfaces, load, sessions |
| TCP server:7009 (utauthd) | terminal | login: who it is, which card; session; heartbeat; smart card commands |
| UDP terminal:port ⇄ server | both | screen (drawing commands), audio, video; keyboard, mouse, status |
| TCP server:7011 (utdevmgrd) | terminal | list of terminal devices: USB, serial port, reader |
| TCP terminal:7777 | server (each service has its own connection) | device I/O: USB (utstoraged), serial port (utseriald) |

There is no encryption: in SRSS 4.0 `Crypto.java` of utauthd is not used, everything is plaintext.
There is no clipboard in the protocol (workaround — `docs/CLIPBOARD.md`).

The terminal is called **SN** — its MAC in 12 hex digits (`080020…`; the emulator uses a pseudo-MAC, it does not
appear on the network, it is only the terminal name in the protocol). On the server the terminal device is
`/tmp/SUNWut/units/IEEE802.<SN>/…`.

## Server announcement (UDP 224.101.101.101:7009)

Every server sends text of lines separated by `\n` every 20 s:

```
host=NAME … cpus=N clock=MHz load=AVERAGE starttime=UNIX time=UNIX …
interface=NAME ip=HEX mask=HEX …            (one per terminal network interface)
sessions=N idles=N
```

`ip`, `mask` are hex (`c0a82001` = 192.168.32.1). The emulator listens to the group on every interface
(with `INADDR_ANY` — only on the interface of the default route); it removes a server that has been silent for 2 min
from the list. The announcement is not required for the terminal: the server address can be set directly.

## TCP 7009 (utauthd): login and session

Text: a line `COMMAND key=value …\n`. Before the first line, a real DTU sends 2 and 6 zero
bytes — the server skips them.

**Startup (without a card):**
```
DTU: infoReq MTU=1500 _=1 barrierLevel=430 cause=insert ddcconfig=1:0 event=insert id=<SN>
     initState=1 pn=<terminal UDP port> startRes=WxH:WxH state=disconnected tokenSeq=1
     type=pseudo fw=<firmware> hw=SunRayP9 namespace=IEEE802 sn=<SN>
SRV: connInf useReal=true tokenSeq=1 module=StartSession.m1 access=allowed token=pseudo.<SN>
DTU: connRsp _=1 access=allowed pn=<port> state=connected tokenSeq=1 fw=… hw=… namespace=… sn=…
```
`hw` and `sn` are mandatory; a real DTU also sends `clientRand`, `keyTypes`, `firstServer`, `realIP` —
SRSS 4.0 does not require them (`firstServer` is the address of the first server the terminal contacted,
8 hex digits; the emulator names it). `startRes` is the monitor resolution (the session starts in it and keeps it until
exit). The token without a card is `pseudo.<SN>`: each terminal has its own session.

**Heartbeat:** every ~20 s `keepAliveReq _=1 byteCount connTime idleTime latency lossCount pktCount pn
state …`, the server replies with `keepAliveCnf`.

**Smart card.** When inserted, the terminal removes the pseudo-token and names the card:
```
DTU: infoReq _=1 event=remove type=pseudo id=<SN> pn state=connected
DTU: infoReq … event=insert type=Asyncunknown id=0x0000000000000000 atr=<ATR> atr.hs=… atr.hist_len=…
     initState=0 tokenSeq=2 …
SRV: discInf access=denied   (×2; DTU: discRsp state=disconnected)
SRV: controlSmartCard tag=… head=<CLA INS P1 P2> command=apduInf [rlen=…] [tdata=…]
DTU: infoSmartCard apdu_result=1 status=<SW> [rec_data=… rec_len=…] tag=…
…
SRV: connInf token=<TYPE>.<NUMBER> tokenSeq=2    ->   DTU: connRsp (new pn)
```
The server reads the card number itself using scripts `/etc/opt/SUNWut/smartcard/*.cfg` (utauthd's stack
language SmartCardID: comparing ATR, APDU, number — from the response; no crypto processor is used).
The token `TYPE.NUMBER` is registered to the user (`utuser`). If the terminal names the type and
number immediately (`type=MicroPayflex id=…`), the server accepts them without APDU.
Response fields: `apdu_result` 1/0, `proc_byte`, `status`, `rec_len` (hex), `rec_data`; besides `apduInf` —
`cardReset` (reply `reset_result`, `atr…`), `cardProto` (`protocol=T=1`, reply `cardProto_result`),
`cardPTS` (`cardPTS_result`); keys `hash_bitmask`, `sync`, `noretry`, `led`.
Removal: `infoReq _=1 event=remove id=0 … type=card`, then `infoReq … event=insert type=pseudo
id=<SN>` (`tokenSeq` +1); the server — `discInf` ×2 and `connInf token=pseudo.<SN>`.

Cards tested with the emulator: MicroPayflex (ATR `3b6900002494010301000100a9`; SELECT 0002, READ
RECORD 8 bytes = number), Payflex — the card Sun supplied for Sun Ray (370-4328-01; ATR
`3b6900002494010201000101a9`, `Payflex-All.cfg` gives type `Payflex`; the same SELECT 0002 and READ RECORD 8),
ACS ACOS3 (`Acos3_16K.cfg`: SELECT `80a40000 ff00`, READ RECORD `80b20000` 8).

**Server group (failover group): redirection.** Servers with a common group signature know about
each other's sessions. The server the terminal connected to does not send it anywhere itself — it creates
a session on itself (login screen). Redirection is done by `utswitch`: `utswitch -t` from the standard `Xsetup` and `Xreset`
of dtlogin (before the login screen and after logout from a session), `utswitch -h SERVER`, `utselect`. With `-t`
the terminal goes to the server where this token has an open session, or if there is none — to the less
loaded server. Command to the terminal (verified on three SRSS 4.0 servers, 2026-11-12):
```
SRV: redirectInf redirectProps=tokenSet\075pseudo.<SN>\040doamgh\075true realId=<SN> authport=7009
     realType=pseudo authipa=c0a83202 roamInitiated=false authtoken=pseudo.<SN> tokenSeq=1
DTU: (closes the connection, connects to authipa:authport — an 8-hex-digit address)
DTU: infoReq … cause=redirect … firstServer=<first server> realId=<SN> realType=pseudo
     roamInitiated=false tokenSet=pseudo.<SN> doamgh=true
SRV: connInf … token=pseudo.<SN>            (this token's session on the new server)
```
`redirectProps` are properties for the new server, `\ooo` are the octal codes of `=` and space; the terminal
passes them as its own parameters. This is how a real DTU does it (SRSS 4.0 logs from 2016: `CLAIMED …
PARAMETERS: {… cause=redirect, firstServer=c0a80002, realId=…, realType=acos3_16k,
roamInitiated=false, tokenSet=…, doamgh=false …}`). The old server writes `DISCONNECT …
discReq-or-terminated`; its login screen remains disconnected and is reaped by the "reaper" after 15 minutes.

If the server does not respond, the DTU goes through the `AltAuth` list from DHCP (all servers in the group), then searches for a server
by broadcast. Emulator: server list on the command line (`SERVER,SERVER…`), server silence for
50 s (two missed `keepAliveCnf`) — reconnect, failure — next server; with one specified
server — a server of the same network from announcements.

## UDP: screen, audio, video (server → terminal)

Packet: 16-byte header `seq | 0 | terminal round echo | ? | ? | ? | 0x0100 | 0x0900` (0x0908 —
body compressed with LZ). The Xsun stream starts at seq 1, utaudio and mproxy — at 0. The round echo is 0 until the server
has received at least one packet from the terminal (the first 7 Xsun packets, 2 for utaudio, 4 for mproxy); after that
it is never zero in captures. Each server (Xsun, utaudio, mproxy) takes a random UDP port from
40000–42000 — a new Xsun after logout can take the previous one's port: such a stream is recognized by
the zero echo (srclient: `udp_io`). After that — commands **in a continuous stream across packet boundaries**: an incomplete command
continues in the next packet; header field [2] is how many continuation bytes are at the start of the packet (after
a loss, parsing starts from the first complete command). Byte order is network order.

Command: `op u8 | flags u8 | iseq u16 | x u16 | y u16 | w u16 | h u16` + data (lengths of all —
`newtCmdLen` in libutmedia). Colors are an Xsun pixel `0x00BBGGRR`: in a6 the bytes are **B G R**, in the rest —
`xx B G R`. Bitmaps are rows of `rup(w,8)/8` bytes, everything aligned to 4.

| op | data | meaning |
|---|---|---|
| a1 | `4·w·h` | ? (at the start, usually 1×1) |
| a2 | 4: color | fill rectangle |
| a3 | color + bitmap | fill by mask (1 — color, 0 — leave untouched) |
| a4 | 4: sx, sy | copy area |
| a5 | color0 + color1 + bitmap | two-color bitmap |
| a6 | rows of `rup(3w,4)` bytes B G R | pixels |
| a7 | `rup(6 + luma + 2·chroma, 4)` | YUV video (below) |
| a8 | 8 | mouse bounds |
| a9 | 8 (background, foreground) + `rup(2·rb·h, 4)` | cursor: shape and mask consecutively, `rb = rup(w,8)/8`; x, y — hotspot; 0×0 — hide |
| ab | 4 | keyboard LEDs |
| ac | 8 | auxiliary (before b1/a7: `00000001`, previous iseq) |
| af | 12 (ff) | iseq marker — waits for acknowledgment |
| b1 | `rup(cnt·nch·2, 4)` | audio (below) |
| b9, d1 | 0 | auxiliary (d1 — end of initial exchange) |
| d8 | `8·y` | auxiliary |
| ad, ae, b0, b3–b5, ba–bd, bf | — | compressed Xsun commands (text from glyph cache, rectangle lists, lines, compressed images); the server sends them only if the terminal declared them in c5 — without them it draws with simple commands |

**Audio b1** (shared iseq counter): `x = aseq<<12 | phase`, `y = samples in block − 1`,
`w = nch<<12 | cnt`, `h = (nch−1)<<12 | interleave−1`; data — `cnt·nch` int16
big-endian samples at block positions `phase, phase+interleave, …` (packet loss thins the block rather than breaking
the audio). The rate is always 48 kHz (the server resamples), stereo — L R alternating. Mixer volume —
sample scaling on the server, there is no separate command; the DTU's own volume (keys) is at the terminal,
reported to the server in c6. b1 may be truncated by the end of a packet — the samples that arrived are taken. Audio
is sent by the session's `utaudio` process in its own stream (its own port and numbering).

**Microphone** (recorded from a DTU, analog headset in the terminal's jacks). While the session program reads
`/dev/SUNWut/utaudio/N`, utaudio sends the terminal a **b2** command every 2 s: `x = 0`, `y` — 0x12bf in
the first, then 0x017f (meaning not determined), `w = h = 0`, data 8 bytes: IPv4 address and UDP port of the server to
send audio to, `0000`. End of recording — b2 with `y = 0xffff`. The terminal replies to each b2 with command
**`c9 | time`** with data `port u16 | 0000` — the port from which audio will go (5498), 0 when stopping.
Audio goes from this port to the specified address in packets of 528 bytes, 200 per second: 16-byte header
(`seq | 0 | 1 | 0 | 0x00cb | 0x0010 | 1 | 0`), **ac** command (8 bytes: `00000001`, previous iseq) and
**b1** command in the same format as for output: `x = 0`, `y = 239`, `w = 0x10f0` (1 channel, 240
samples), `h = 0`, then 240 int16 big-endian samples — **mono, 48 kHz**, 5 ms per packet; iseq is shared by ac
and b1 (+2 per packet). The server gives the program the format it requested (AUDIO_SETINFO; by
default μ-law 8 kHz), converting it itself. The level from the analog headset is low (peak ~5000), with a
noticeable 50 Hz hum.

**Video a7** (mplayer `-vo x11:tsrt` → session `mproxy` → terminal): `src_w, src_h u16`, `00`, flags
`dpcm<<6 | subx<<3 | suby` (sub 3 = 4), then `src_h` luma rows (dpcm: 4-bit codes, high
nibble first, `pred = clamp(pred + q[code])`, pred = 0x80 at the start of a row,
`q = -100 -80 -60 -40 -20 -10 -4 -1 1 4 10 20 40 60 80 100`; otherwise one byte per pixel), then U and V at
`ceil(w/subx) × ceil(h/suby)`; YUV → RGB per BT.601; x, y, w, h — destination (with scaling). mproxy
works only if the terminal declared a7 in c5 and reports bandwidth (terminal header [8]).

**Multiple streams.** Several processes send to one terminal UDP port: the session's Xsun (a new one on
card insert/remove and after logout), utaudio, mproxy — each from its own port and with its own
numbering. Each gets its own initial c6/c7/c1/c2/c5 and acknowledgments; input — Xsun only.

## UDP: input and status (terminal → server)

16-byte header: `seq | 0 | round | 0x07d0 | bandwidth (×8 KB/s) | 0x00ff | last accepted server seq | 0x0900`
(0x0908 — request LZ). An empty packet `header + 0000` is an acknowledgment. Commands —
a word `type<<24 | time 24 bit (ms)` + data:

- `c1` keyboard: `00 | layout | modifiers u16 | 6 USB HID codes | 0000`. Modifiers: 1 Ctrl,
  2 LShift, 4 Alt, 8 LMeta, 0x20 RShift, 0x40 AltGr, 0x100 Num, 0x200 Caps. Layout — HID
  bCountryCode (number in Xsun's `keytable.map`: 33 US, 23 Russia). While a key is held, the terminal
  repeats the state every ~0.5 s — without this Xsun does not auto-repeat. Layout switching —
  in the session (Alt+Shift), not by the terminal.
- `ca` — same as c1, with an event number (sent together with c1).
- `c2` mouse: `0x40|buttons | x | y | 0`, buttons 1, 2, 4, wheel — 8 and 0x10.
- `c4` — redraw request for missing data: `c4 | 1 | first iseq | last iseq` (after loss).
- `c5` — capabilities: a word `op<<24 | parameter` for each output command the terminal supports
  (Sun Ray 3: a6 1e40d5, a2 1cb001, a5 25e00c, a3 27d00c, a4 27d003, a7 2ce069, b9 002040, aa 001001,
  d2 011fff, compressed…).
- `c6` — the string "com.sun.corona:P1:SunRayP9-<firmware>" and a binary tail; it contains the DTU
  volume (`u16`, 0x1f maximum) and mute. Sent again on every change.
- `c7` — three rectangles: maximum (0,0,0x1400,0x0640) and current mode (0,0,W,H) twice.
- `cb` — status (every 0.1–0.5 s).
- `c9` — reply to b2 (microphone): `port u16 | 0000`, see above.
Start: empty packet, c6, c7+c1+c2, c5 (after the first packet from the server).

## TCP 7011 (utdevmgrd): terminal devices

Lines separated by `\n`. The terminal connects itself: `connect`, then each device and interface:

```
device term=IEEE802.<SN> bus=usb usb.curconf=0 rddver=1,2 devid=N owner fda=no termip=IP:7777
       callme=dtu nunits=1 class=0.0.0 prod=VID.PID.bcdDevice usb.devidx=1.2.3 usb.devmisc=18.1.1
       usb.usb=210 usb.maxpkt=40 manuf=?ucs-2:x-ms-0409;STRING model=… serial=… addr=1.1.2.8 t=…
unit   term=… bus=usb addr=… devid=N unitid=CONF.INTERFACE.ALT class=8.6.80 owner
       [usb.iconf=…] usb.conf=+BASE64- t=…
```
VID, PID, class are decimal; bcdDevice, bcdUSB, maxpkt, `t` are hex; spaces in strings are `_`; `addr` is
the path through hubs (the DTU's own hubs are `1.1`, `1.1.2`), the last number is the device number
in 7777 messages; `usb.conf` is the configuration descriptor in full (base64 without `=`, in `+…-`). The server
claims a device: `allocate term=… bus=usb addr=… owner=SERVER_IP:PORT uid=0 lease=none` (and with
`unitid=`), the terminal repeats `device`/`unit` with the owner. Disconnect: `unit … owner` (empty), then
`detach term=… bus=usb addr=… devid=N`. Heartbeat: `beat t=…` — the server echoes it; the server sends its own every
20 s. Serial port — `bus=ser addr=0`, reader — `bus=sc sc.props=sc.status:in_sc.atr:…`.

## TCP 7777: device I/O (server → terminal)

The server connects (`callme=dtu`), one connection per claimed device. Message —
16-byte header (network order):

| bytes | field |
|---|---|
| 0–1 | `UT` |
| 2–3 | total message length |
| 4–5 | code |
| 6–7 | data length (bulk: how much to send / receive; the reply repeats it) |
| 8 | device number (last number of `addr`) |
| 9 | endpoint (0x81 IN, 0x01 OUT, 0 — control) |
| 10–11 | echo in the reply (for the serial port — command) |
| 12–15 | in a request — a value; in a reply — status: ≥ 0 — bytes transferred, < 0 — error `0xfff0fffX` |

**USB (utstoraged):** 0x61/0x62 — open/close the endpoint channel; 0xb4 — control request
(8-byte setup in little endian, for OUT — data); 0x87 — bulk OUT; 0x96 — bulk IN; 0x42 — interrupts;
0x34 — server heartbeat (the terminal echoes it; 3 without a reply — disconnect); 0x36 — release after
`detach`. No more than 0x800 bytes per message, each waits for a reply. Errors: X = 4 — STALL (the server does
clear halt and Bulk-Only reset recovery), `fff0fffb` — SET_INTERFACE refused. Sequence: SET_CONFIGURATION
1, GET_INTERFACE, open 0x81 and 0x01, after 2 s GET MAX LUN, then Bulk-Only (CBW 31 bytes, data, CSW
13 bytes). More details, with speed and the server patch — `docs/STORAGE.md`.

**Serial port (utseriald):** the device on the server is `$UTDEVROOT/dev/term/a`. Each open —
`allocate … bus=ser addr=0 unitid=0` over 7011 and its own 7777 connection:
- `1002` — configuration, reply — the same header with value 0: `0001` speed (Solaris B-speed
  code: 9 — 1200, 13 — 9600, 14 — 19200, 15 — 38400, 18 — 115200), `0002` bits per character, `0003`
  stop bits, `0004` parity (0 none, 1 odd, 2 even), `0006` RTS/CTS, `0007`/`0008` XOFF/XON, `0009`
  XON/XOFF, `000a` flush queues (1 receive, 2 transmit, 3 both), `000c`/`000d` raise/drop lines
  (TIOCM bits), `000e` — line status, `000f` — wait for transmit;
- `1003` — data to the port; the terminal returns the message when the data has been sent;
- `1004` — read up to [6] bytes: the terminal holds the request and replies when bytes arrive;
- `1001` — close (`0b08`, `0c08` → reply `fff0fffc`, a pending `1004` is released with an empty reply).
Open: settings, `000c 6`, `000e`, `1004`; close: `000f`, `0006 0`, `000a 3`, `000d 4`, `1001`.

## What the emulator does not do (yet)

LZ packet compression, compressed Xsun commands (b3–b5, bb, ba, ad/bf…), Sun Ray DHCP parameters
(the terminal learns the server from the announcement or from configuration), firmware updates, DTU OSD menu.
