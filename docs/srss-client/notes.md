# Sun Ray Software Client (SRSS 4.0) — Research

**English** | [Русский](notes.ru.md)

Goal: a program that works as a Sun Ray DTU against SRSS 4.0 — in a VM or on any
machine. Target environment — Solaris 10 x86 (build — a Solaris 10 VM: Sun Studio, X11 headers),
prototypes — Debian 13 on the host. Low priority (todo).

## Summary as of 2026-10-22 02:00

**The Python prototype works**: `tools/srss-client/sr_client.py` authenticates with utauthd
on the test server, receives the Xsun screen, renders it into a frame (PPM), sends keyboard and mouse — root/root login,
TX dialogs, TX desktop. There is no window yet — the frame
is written to a file; input — via the `SR_SCRIPT` script.

Launch (host, the test server's terminal network on bridge term_test):
```sh
sudo ip addr add 192.168.14.250/20 dev term_test     # outside the SRSS DHCP range (192.168.0.16+254)
cd tools/srss-client
SR_SCRIPT="6:click:500,430;7:type:root\n;9:type:root\n;16:click:510,652;24:click:330,654" \
  python3 sr_client.py 192.168.0.1 90 1024x768 /tmp/sr.ppm     # a frame every 5 s
```
`replay.py PCAP SRCPORT OUT.ppm [W H]` — render a stream from a capture; `pcapdump.py PCAP flows|tcp|udp`.

**The C/Xlib client works** (2026-10-22 02:10): `tools/srss-client/srclient.c` — an X window, live
keyboard (X keysym -> USB HID) and mouse, cursor from the server (a9 -> XCreatePixmapCursor), retransmission
of lost data. Builds on Debian (`cc ... -lX11`) and on Solaris 10 (Sun C 5.7, no warnings);
the Solaris binary was run on the test server (output — to Xvfb on the host): login, TX desktop. UDP loss:
server header field [2] = continuation bytes of the previous command at the start of the packet — after a loss
parsing continues from the first whole command, the server receives `c4 | 1 | first iseq | last iseq`
(Xsun Damage queue) — it redraws what was missed (verified). Late packets are dropped.
UDP receive buffer — up to 8 MB (Solaris: no more than udp_max_buf, 2 MB).

Input verified (name field: “Abc-123 xyz” — case, digits, symbols). Card: `-c TYPE.ID` -> infoReq
`type=TYPE id=ID` -> `connInf ... token=MicroPayflex.00001234deadbeef` (the server accepts it; with
a registered card the server substitutes the name, as with a real one). Output: at 32 bpp
0x00RRGGBB — direct write into XImage (otherwise XPutPixel).

Headless check (host): `Xvfb :77 -screen 0 1100x800x24 &; DISPLAY=:77 srclient 192.168.0.1`,
input — `xdotool`, snapshot — `xwd -root | ffmpeg -f xwd_pipe -i - -pix_fmt rgb24 out.png` (without
`-pix_fmt rgb24` the PNG comes out with zero alpha — “white screen”).

**Sound works** (2026-10-22 02:24): `srclient -a FILE` records the session audio (48 kHz, 16-bit, machine
byte order; on Solaris `/dev/audio` is configured via AUDIO_SETINFO). Verified: a 1 kHz μ-law 8 kHz tone,
written to the session's `/dev/SUNWut/utaudio/N` (AUDIODEV from the session environment), arrived as 2.00 s of
1000 Hz; the X ring (b1 from the Xsun stream) — likewise. Linux: `srclient -a /dev/stdout ... | aplay -f S16_LE
-r 48000 -c 1` (channel — from the h field; utaudio is mono).

**Multiple connections**: several server processes send to one DTU port, each from its own port and
with its own numbering — the session's Xsun (a new stream on card insert/eject and after logout) and
the session's `utaudio` (the `/opt/SUNWut/bin/utaudio` process per session; connects on the first sound).
A real DTU sends its own startup set c6/c7/c1/c2/c5 and acknowledgements to each; input and cb — only
to the session (Xsun). srclient keeps up to 4 connections, input goes to the one that drew last.

## Materials (outside git — `build/srss-client/`)
- `srss40/` — SRSS 4.0 files from the test server: `ddxSUNWsunray.so.1` (the Xsun module, output to the DTU; not stripped),
  `utauthd.jar` and modules, `utaudiod`, `libutmedia.so.1`, `utdevmgrd`.
- `dec/` — Java, decompiled with CFR (`cfr.jar`): `utauthd/auth/utauthd/Terminal.java` — the DTU dialog.
- `dc/ddx/*.c` — the Xsun module, decompiled with Ghidra 12.1.4 headless (831 functions): `newtEnqueueEvents`
  (DTU->server packets), `newtMessageFlush` (packet assembly, LZ), `newtDatagramSend`, `lz_encode`,
  `dwt_encode`, `diffEncode`. To reproduce: `ghidra_*/support/analyzeHeadless gproj ddx -import FILE
  -scriptPath gscripts -postScript DecompFuncs.java OUTPUT ALL` with `JAVA_HOME=build/srss-client/jdk-21*`.
- `cap/dtu-s6.pcap` — DTU (2026-10-22 04:33–04:38): user1 login with a card (panel applet error —
  todo), holding “a” (auto-repeat), card eject and insert.
- `cap/dtu-s5.pcap` — DTU (2026-10-22 03:16–03:29, 181 MB): mplayer sound (a1 μ-law — does not
  play, a2 44.1k stereo L440/R880, a3 48k stereo L1000/R300, a4 22k sweep), mplayer video
  (tsrt: v1 320×240, v2 640×480, v1 -fs) — streams 40652/40726/40763/40689 (a7), without acceleration
  (`-vo x11`: Xsun 40018, compressed commands), sound — 41734. Files — `build/srss-client/media/`.
- `cap/dtu-s4.pcap` — DTU (2026-10-22 02:44–02:46): login, volume up/down/Mute keys, logout.
- `cap/dtu-s3.pcap` — DTU recording (2026-10-22 02:28–02:33): user1 login with a card, typing text,
  Caps Lock, Alt+Shift, sound `cat email.wav > $AUDIODEV` (after manually selecting the device),
  mixer volume (minimum, maximum), logout. No volume keys in the recording, no microphone.
- `cap/dtu-s1.pcap` — recording of a real Sun Ray 3 (test server, 2026-10-22 01:39–01:43): boot
  to the login window; boot with a card, user1 login, desktop, logout.
- `cap/dtu-s8-serial.pcap` — DTU serial port (2026-10-29): opens, `stty` settings, data,
  loopback on the DTU connector.
- `prot.ps`, `p.txt` — Paul Evans's document.
- Public: Kuhn <https://www.cl.cam.ac.uk/~mgk25/sunray/protocol.html>, Evans
  <http://www.leonerd.org.uk/sunray/prot.ps> (firmware 1.x, 2003). No open implementations exist.
- There are no Sun Ray sources on the Solaris 10 build VM (only Solaris X11 /devel/X).

## Protocol

### TCP 7009 (utauthd) — text `COMMAND k=v ...\n`, unencrypted (Crypto.java is not used)
- DTU: `infoReq MTU=1500 _=1 barrierLevel=430 cause=insert ddcconfig=1:0 event=insert id=<sn>
  initState=1 pn=<UDP port> startRes=WxH:WxH state=disconnected tokenSeq=1 type=pseudo
  fw=<firmware> hw=SunRayP9 namespace=IEEE802 sn=<MAC hex>`. A real DTU also sends `clientRand`,
  `keyTypes`, `firstServer`, `realIP` (hex) — SRSS 4.0 does not require them. `hw`, `sn` are mandatory.
  Before the lines a real DTU sends 2/6 zero bytes — the server skips them.
- Server: `connInf useReal=true tokenSeq=1 module=StartSession.m1 access=allowed token=pseudo.<sn>`
  (with a card — `type=<card> id=<number>`, then module/token are per the card).
- DTU: `connRsp _=1 access=allowed pn=<port> state=connected tokenSeq=1 [dmXid=..] fw hw namespace sn`.
- Every ~20 s the DTU sends: `keepAliveReq _=1 byteCount connTime idleTime latency lossCount pktCount pn state
  ...`, server: `keepAliveCnf`.
- TCP 7011 (utdevmgrd): `connect`, `beat t=..`, `device ...`/`unit ...` (DTU USB devices) —
  not needed for the screen.

### UDP server -> DTU
Header 16 bytes: `seq | 0 | DTU round echo | ? | ? | ? | 0x0100 | 0x0900 (0x0908 — LZ mode)`.
Then commands, as a continuous stream across packet boundaries (an incomplete command continues in the next
packet after its 16-byte header). Command: `op u8 | flags u8 | iseq u16 | x | y | w | h u16`
+ data:

| op | data | meaning |
|---|---|---|
| a1 | `4·w·h` | ? (start, usually 1×1) |
| a2 | 4: color `xx BB GG RR` | rectangle fill |
| a3 | 4 color + bitmap | fill by mask (1 — color, 0 — leave untouched) |
| a4 | 4: sx, sy | area copy |
| a5 | 4 color0 + 4 color1 + bitmap | two-color bitmap |
| a6 | rows of `rup(3*w,4)` bytes, **B G R** | pixels (rows aligned to 4) |
| a8 | 8 | mouse boundaries |
| a9 | 8 (colors: background, then foreground) + `rup(2·rb·h, 4)` | cursor: shape and mask back to back (`rb = rup(w,8)/8`), 4-byte alignment shared; x,y — hotspot |
| ab | 4 | keyboard LEDs |
| ac | 8 | ? |
| af | 12 (ff) | Pad — iseq marker, waits for acknowledgement |
| b9, d1 | 0 | service (d1 — end of startup) |
| d8 | `8·y` | service (usually y = 0) |
| b1 | `rup(cnt·nch·2, 4)` | sound, see below (sent without declaration in c5) |
| a7 | `rup(6 + luma + 2·chroma, 4)` | YUV video (see below) |
| ad, bf, b3… | ? | compressed — do not declare in c5, purpose — below |

Colors everywhere — the Xsun pixel `0x00BBGGRR`: in a6 the bytes are B G R (`cpy32to24`), in a2/a3/a5/a9 —
`xx B G R` (before 2026-10-22 03:00 they were read as RGB — red and blue were swapped: “the desktop
was brown”, the Firefox fox was blue). Bitmap: rows of `rup(w,8)/8` bytes, everything aligned to 4. Lengths of all commands — `newtCmdLen` in
`dc/libutmedia/newtCmdLen.c` (server->DTU and DTU->server; c2 — 8 or 12 bytes depending on the high bits of byte 5).

**Xsun compressed commands** (who sends them — ddx functions; formats not yet analyzed; the server sends them only
if they are declared in c5, otherwise it draws with simple ones — a software client needs them only to save
bandwidth): b3 — glyph into the DTU cache (`newtCacheGlyph`), b4/b5 — text from the cache (`newtCachePolyText*`,
`newtCacheImageText*`); bb — rectangle list (`newtPolyFillRect`); ba — copy with a
raster operation, 8 bytes (`newtSiphonAreaCopy`, “N_DOROP”); b0/bd — thin lines and segments
(`newtZeroLine/Segment`); ae/bc — filling of row spans (`diffEncode`, `newtOutputFillSpans`);
ad/bf — compressed images (`newtOutputLC`). Order of work: text (b3–b5, most savings),
bb, ba, then ad/bf. Verification — `replay_server.py` on the Xsun 40018 stream from `dtu-s5.pcap` (there the DTU
declared everything): the client must reproduce the screen.

**Video a7** (libutmedia `nv_send_frame`, `nv_compress`, `qtables_init`). Path: `mplayer.bin -vo
x11:tsrt` (mplayer wrapper) sends YUV frames over TCP to `hostname:6100+display`
(`PORT_SHIFT`; function `config`) — there **`mproxy.bin`** (started per session by
`utaction` from Xsession), it learns the DTU address via `ut_sessionTarget` and sends
a7 on its own connection (before each a7 — `ac`). mproxy reads TCP without parsing into messages (each
`recv` — a whole message `length u32 + data`): a short read -> `Exit with code = -2`. That was the case with
srclient: in the DTU header [8] — bandwidth (×8 KB/s); Xsun reads it with ntohs, while libutmedia
(`handleBackChannel`) — as is (x86): our `0x0100` gave mproxy 8 KB/s, it fell behind, and mplayer's data
came in chunks. A real DTU sends `00 01`…`00 0d` (libutmedia: 2–27 MB/s). srclient now sends
`0x0404` (the same in both byte orders, ~8 MB/s). x,y,w,h — destination (with scaling); data:
`src_w, src_h u16`, `00`, flags `dpcm<<6 | subx<<3 | suby` (sub 3 = 4), then `src_h` rows of luma
(dpcm: 4-bit codes, high nibble first, `pred = clamp(pred + qtab[code])`, pred = 0x80 at
the start of a row, `qtab = -100 -80 -60 -40 -20 -10 -4 -1 1 4 10 20 40 60 80 100`; otherwise one byte per pixel),
then U and V at `ceil(w/subx) × ceil(h/suby)`; YUV->RGB BT.601. Recording: tiles 320×4, flags 0x52
(dpcm, 2×2). Without a7 in c5, tsrt does not work this way (srclient declares a7 with the Sun Ray 3 parameter 0x2ce069).
Verified: `replay_server.py` + srclient — testsrc2 frames from the `dtu-s5.pcap` capture.

**Sound b1** (`newtBell` in ddx, `audio_flush` in libutmedia; iseq — the shared command counter):
`x = aseq<<12 | phase` (aseq — block number, 4 bits), `y = samples in block − 1`,
`w = nch<<12 | cnt`, `h = (nch−1)<<12 | interleave−1`; data — `cnt·nch` 16-bit samples
big-endian: block positions `phase, phase+interleave, …` (a lost packet thins out the block rather than breaks
the sound; srclient fills gaps with the previous sample). Sample rate 48 kHz.
- X ring: block 960 (20 ms), interleave 6, phases 0 and 3 are sent, 160 samples each;
- to a real DTU (`dtu-s3.pcap` capture): block 800, 1 channel, interleave 2 (phases of 400); occasionally
  a block of 800 in one piece with `h = 0x0040` (flag 0x40 — ?). Volume (mixer) — sample scaling on the
  server: peak 32124 at normal, 80 at minimum, 32767 at maximum; there is no separate command;
- to our client, utaudio: block 4800 (100 ms), interleave 7, phases 0–6 of 686 samples, 1 channel; before each b1
  the `ac` command (8 bytes: `00000001`, previous iseq). Start of stream: `ac`, `d8`, `d1` with no data;
- stereo (`dtu-s5.pcap`): `w = 0x2xxx`, `h = 0x10xx`, L R samples alternating; the server resamples everything to
  48 kHz, block and interleave change (44.1 kHz stereo: block 2160, interleave 7; 48 kHz: 1968/6;
  22 kHz mono: 2400/4). **b1 is truncated at the packet end**: 233 pairs declared, 228 in the packet, in
  the next packet continuation = 0 — srclient takes the samples that arrived;
- mixer volume — sample scaling: in the capture peaks from 75 (quiet, audible on a DTU thanks to its own
  volume) to 32767; srclient does not control volume (todo: own volume/gain);
- 22.05 kHz (a4, 5 s sweep) the server sent in 3.65 s — utaudio's rate conversion is wrong (the sound is
  ~1.37 times higher; same on a DTU); mplayer of this build does not play μ-law .au (immediately End of file).
srclient always writes stereo (mono is written to both channels); launcher: paplay `--channels=2`.

### UDP DTU -> server
Header 16 bytes: `seq | 0 | round (increases with each packet-message) | 0x07d0 | bandwidth (bwGrant)
| 0x00ff | last accepted server seq (acknowledgment) | 0x0900` (bit 3 = 0x0908 — request LZ
compression of the whole packet: the body starts with “LZ”; the prototype does not support it — sends 0x0900).
Empty acknowledgement packet: header + `0000`. Commands — a 32-bit word `type<<24 | timestamp
24 bits (ms)` + data:
- `c1` keyboard: `00 | layout u8 | modifiers u16 | 6 USB HID codes | 0000` (modifiers:
  1 Ctrl, 2 LShift, 4 Alt, 8 LMeta, 0x20 RShift, 0x40 AltGr, 0x100 Num, 0x200 Caps). Layout —
  the keyboard's HID bCountryCode = number in `/usr/openwin/etc/keytables/keytable.map` (type 6): 33 US,
  23 Russia; the DTU sends 0x21 until the keyboard is identified; the user's Sun keyboard — 29 (not in
  keytable.map). srclient: `-k CODE` (default 33). Russian — by switching in X (Alt+Shift).
- `c2` mouse: `0x40|buttons | x | y | 0` — buttons 1, 2, 4 (1–3), 8, 0x10 (4, 5 — wheel up/down;
  `newtMouseEnqueueEvent`); the top 2 bits of the byte — PtrDim: Xsun queues only 1 (x, y),
  2 and 3 (lengths 12 and 20) are only printed to the debug log;
- `c5` capabilities: one word `op<<24 | parameter` per output command (on Sun Ray 3: a6 1e40d5, a2 1cb001,
  bb, a5 25e00c, a3 27d00c, a4 27d003, ba, a7, ae, bc, b4, b5, ad, bf, 90, b3, b9 002040,
  aa 001001, d2 011fff). The prototype declares a6 a2 a5 a3 a4 aa b9 d2 — the server draws only with them;
- `c6` capability string “com.sun.corona:P1:SunRayP9-<fw>” + binary tail (taken from the capture); in the tail
  — DTU volume: after `1b71d0ff 0000003a 00000000 00000000` comes `u16 level` (0x1f maximum,
  volume keys — step 2; our C6 — 0x0f), `0020 0006 0006 0000`, then `u32 mute` (1 — no
  sound). The DTU sends c6 again on every change; volume/Mute keys are handled by the DTU itself
  (its own volume and level image on screen), the server receives an empty event in ca, and the server only
  redraws the volume icon in the tray from c6 (`dtu-s4.pcap` capture, 35–42 s);
- `c7` three rectangles: maximum (0,0,0x1400,0x0640), current mode (0,0,W,H) ×2;
- `cb` status (every ~0.1–0.5 s; taken from the capture as is), `c4` — redraw request;
- **auto-repeat**: while a key is held, the DTU repeats the keyboard state every ~0.5 s (`ca` with the same
  code and a new number; `dtu-s6.pcap`), character repetition is done by Xsun; without these repeats Xsun does not
  repeat (one press — one character). srclient repeats c1 every 0.5 s while the key is held;
- `ca` the same as c1, with an event number: `ca|ms | n u8 | layout u8 | modifiers | 6 HID | 0000`
  (sent together with c1; not needed).
Startup: empty packet, c6, c7+c1+c2, c5 (after the first server packet).

## User verification (host, launcher, 2026-10-22 03:00)
- colors were wrong — fixed (BGR);
- Ctrl+C in the terminal with a Russian host layout did not work — XLookupKeysym in XKB takes the group from
  the state, the Cyrillic keysym was not translated to HID, the key was not sent at all. Now the keysym of the
  first group is used (XkbKeycodeToKeysym), layout is switched inside the session. Re-check: Ctrl+C
  with the Russian layout of the **session** inserts “с” — the client sends the same as a DTU (`c1`: mod. 0001 +
  HID 06, verified from the capture), so this is how the session itself behaves (Xsun/JDS terminal: Ctrl +
  Cyrillic_es). To be checked on a hardware DTU (todo); fix — on the server side;
- cursor clock is white (on a DTU it is black) — in a9 the background color comes first (newtLoadCursor), fixed;
- the window closed after logout — crash: 0×0 cursor (a9 at logout) -> BadValue in XCreatePixmap.
  Now an empty cursor and an X error handler; after logout the server itself connects a new Xsun (the login
  window in the same window).

## Smart card (2026-10-22, `dtu-s1.pcap` capture, `Terminal.java`, `SmartCardID.java`)
Insert on a running DTU (TCP 7009): `infoReq _=1 event=remove type=pseudo id=<sn> pn state=connected`,
then `infoReq … event=insert type=Asyncunknown id=0x0000000000000000 atr=<ATR> atr.hs atr.hist_len
initState=0 tokenSeq=2 realIP …`; over 7011 — `device … bus=sc sc.props=sc.status:in_sc.atr:…`. Server:
`discInf access=denied` ×2 (DTU: `discRsp state=disconnected`), then it reads the card itself — `controlSmartCard
tag=… head=<CLA INS P1 P2> command=apduInf [rlen] [tdata]` -> `infoSmartCard apdu_result=1 status=<SW>
[rec_data rec_len] tag=…` (Payflex: SELECT AID -> 6a82, SELECT 0002 -> 9000, READ RECORD 8 bytes ->
card number), and `connInf token=MicroPayflex.000031db0000010a tokenSeq=2` -> `connRsp` (new pn).
If the DTU names the type and number immediately (`type=MicroPayflex id=…`), the server accepts them without APDU — that is what
srclient does: `-c TYPE.ID` (inserted from the start), `-C TYPE.ID` (not inserted), in the window
**Ctrl+Alt+Shift+C** — insert/eject, SIGUSR1/SIGUSR2 — insert/eject; eject — `event=remove
type=<card>`, then `insert type=pseudo` (tokenSeq +1). srclient answers 6a82 to `controlSmartCard`.
Verified on the test server: insert — a new session (login window), eject — the previous session of the terminal.
**Emulation of the card itself** (`-e`, MicroPayflex only): `type=Asyncunknown id=0x0000000000000000
atr=3b6900002494010301000100a9 atr.hist_len=09 atr.hs=04`, on APDU: SELECT AID (00a40400/0C) — 6a82,
SELECT FILE 0002 (00a40000) — 9000, READ RECORD (00b20000, 8) — number; otherwise — 6d00. Server script —
`/etc/opt/SUNWut/smartcard/MicroPayflex.cfg` (ATR history 9 bytes, ending 00a9). Verified on the test server:
virtual card `MicroPayflex.0000beef00000002` (registered to user2) — the server read the number
and printed “Welcome user2”. Launcher: this card is the default, `-e`.
**Payflex — the Sun card for Sun Ray** (2026-11-10; in the host's reader — a real one, 370-4328-01): ATR
`3b6900002494010201000101a9` (history 9 bytes, `…0101a9`), server (`Payflex-All.cfg`) tries 4 SELECT AID
(6a82), then SELECT FILE 0002 and READ RECORD 8 — token `Payflex.NUMBER`. Emulated the same way (EMU `Payflex`
with this ATR); earlier the Payflex type was emulated with the MicroPayflex ATR, and the server would give the virtual card (including one
copied from the reader) the token `MicroPayflex.…` instead of `Payflex.…`. Verified on the test server:
virtual `Payflex.0000beef0000a5a5` — responses and command order like a real card, the same token.
Eject (`dtu-s6.pcap` capture): 7011 `sc.status:out`, 7009 `infoReq _=1 event=remove id=0 … type=card`,
then `infoReq … event=insert type=pseudo id=<sn>`; server — `discInf` ×2, `connInf token=pseudo.<sn>`
(srclient sends the same).

### Cards from host readers (2026-10-24, `srpcsc.c`)
SRSS 4.0 only identifies the card: scripts in `/etc/opt/SUNWut/smartcard/*.cfg` (`utauthd.jar`
SmartCardID — a stack language) read the number, the crypto processor is not used; token `TYPE.NUMBER` ->
registration on the server -> name. Protocol fields (from SmartCardID bytecode): response to `controlSmartCard` —
`apdu_result` 1/0, `proc_byte`, `status`, `rec_len` (hex), `rec_data`; `atr.hs`, `atr.hist_len` —
hex; commands other than `apduInf` — `cardReset` (response `reset_result`, `atr…`), `cardProto`
(`protocol=T=1`, response `cardProto_result`), `cardPTS` (`cardPTS_result`); keys `hash_bitmask`,
`sync`, `noretry`, `led`. An unrecognized card (`UnknownCard.cfg`) gets no token.
- **Readers:** PC/SC (`libpcsclite.so.1` via dlopen; without it — no readers), poll 0.5 s; a card
  inserted into a reader (and one already inserted at startup) — goes straight into the session (menu, default yes).
- **Adapted card (default):** the number is read once, the way the server script reads it,
  the session gets an emulated card of this type; the card itself is not occupied (workstation programs
  keep working with it — “pass-through” login with the workstation card). Payflex — by its own ATR, SELECT
  0002 + READ RECORD 8; ACS ACOS3 (`Acos3_16K.cfg`: history `410138…` 14 bytes, vendor tag from byte
  7; SELECT `80a40000 ff00` + READ RECORD `80b20000` 8 = serial number, also GET CARD INFO
  `80140000 08`) — from the ATR of old cards: for new cards (ATR `3bbe11000041013806000c800053574d009000`)
  the tag is one byte further, the server script **did not accept** them — with a DTU such a card would not log in;
  fixed on the server: the server installation script adds to
  `Acos3_16K.cfg` a second check — the tag from byte 8, the same token `acos3_16k.NUMBER`;
  contactless (PC/SC ATR `3B 8x 80 01`) — UID (`FF CA`) like MicroPayflex (not verified with a card).
- **As is:** real ATR, server APDUs — to the card (SCardTransmit; T=0: 61xx — GET RESPONSE, 6Cxx —
  retry with Le), `cardReset` — SCardReconnect; on eject from the session the card is reset. A card
  without a read number goes the same way.
- Verified (fake server on 127.0.0.1:7009, exchange from `dtu-s1.pcap` and the Acos3 script): Payflex
  “as is” — responses like a DTU, byte for byte, number `000031db0000010a`, reset; ACOS3 — both modes,
  token `acos3_16k.0b28ce22f33410d6`, card responses = emulation; mode switching on the fly. On
  the real utauthd — on the test server after reinstallation.
- `eTokenPro_all.cfg` (GET DATA `00ca0181`) — eToken is not emulated yet (no card).

## USB: flash drives and optical drives (2026-10-22, `dtu-s7.pcap` capture, utstoraged decompilation)
Recording on the test server: a Smartbuy was inserted, files copied, removed; then a CD/DVD drive with a disc.
USB transport — inside utstoraged itself (usblib.c: `ut_socket_thr`, `process_inpacket`,
`ut_*_pkt`; `build/srss-client/dc/usb-utst3/`).

**TCP 7011 (utdevmgrd)**, lines `\n`. The DTU connects by itself after boot:
- `connect`, then for each device `device …` and for each interface `unit …`, including
  its own hubs (`addr=1.1`, `1.1.2`, `owner=DTU`).
- `device term=IEEE802.<SN> bus=usb usb.curconf=0 rddver=1,2 devid=N owner fda=no
  termip=IP:7777 callme=dtu nunits=1 class=0.0.0 prod=VID.PID.bcdDevice usb.devidx=1.2.3
  usb.devmisc=18.1.1 usb.usb=210 usb.maxpkt=40 manuf=?ucs-2:x-ms-0409;STRING model=… serial=…
  addr=1.1.2.8 t=TIME`.
  - VID, PID and class — decimal; bcdDevice, bcdUSB, maxpkt (bMaxPacketSize0) and `t=` — hex.
  - `t=` — DTU uptime in seconds.
  - Spaces in strings are replaced by `_`.
  - `devid` increments on each connection.
  - `addr` — path through hubs. The last number — device number in 7777 messages.
- `unit … addr=… devid=N unitid=CONF.INTERFACE.ALT class=8.6.80 owner
  [usb.iconf=?ucs-2:…;STRING] usb.conf=+BASE64- t=…`.
  - `usb.conf` — the whole configuration descriptor: standard base64 without `=`, wrapped in `+…-`.
  - On a DTU (full speed) bulk has a max packet size of 64.
- The server replies `allocate term=… bus=usb addr=… owner=SERVER_IP:PORT uid=0 lease=none`, then the same
  with `unitid=`.
  - The DTU repeats `device … owner=… uid=0 lease=none fda=no addr=…` (again after SET_CONFIGURATION,
    with `usb.curconf=1`) and `unit … owner=…`.
  - PORT — the outgoing TCP port of utstoraged's connection to the DTU.
- Heartbeat:
  - The DTU sends `beat t=…`, the server returns the same.
  - The server sends its own `beat` every 20 s, the DTU does not answer it.
- Disconnect: `unit … owner t=…` (owner empty), then `detach term=… bus=usb addr=… devid=N t=…`.

**TCP 7777 (utstoraged -> DTU, `callme=dtu`: the server connects)**. Message — a 16-byte header,
network byte order:

| bytes | field |
|---|---|
| 0–1 | `UT` |
| 2–3 | total message length |
| 4–5 | code |
| 6–7 | data length (bulk: how many bytes to send or receive; the reply repeats it) |
| 8 | device number (last number of `addr`) |
| 9 | endpoint (0x81 — IN, 0x01 — OUT, 0 — control) |
| 10–11 | garbage, repeated in the response |
| 12–15 | in a request — garbage; in a response — status: ≥ 0 — bytes transferred, < 0 — error |

Codes:
- 0x61 — open the endpoint channel, response 0 (otherwise the channel is not open); 0x62 — close.
- 0xb4 — control request: after the header 8 bytes of setup (wValue, wIndex, wLength — little endian),
  for OUT — data. The response — header, setup and IN data.
- 0x87 — bulk OUT, data after the header; response — 16 bytes.
- 0x96 — bulk IN; response — header and data.
- 0x42 — interrupts (HID); not needed for storage devices.
- 0x34 — server heartbeat (16 bytes), sent when idle. If 3 heartbeats in a row go unanswered, the connection
  is closed. Any receive resets the counter, `srusb` returns the same packet.
- 0x36 — release the device after `detach`. On a removed DTU it answered `fff0fffe`.

Details:
- DTU errors: `0xfff0fffX`. utstoraged checks only X: for X = 4 (STALL) it does clear halt and
  reset recovery Bulk-Only. SET_INTERFACE refused by the drive — `fff0fffb`.
- Transfer — no more than 0x800 bytes per message. Each message waits for a response, hence about
  190 KB/s through the DTU.
- Server sequence: SET_CONFIGURATION 1, GET_INTERFACE, open 0x81 and 0x01, after 2 s
  GET MAX LUN, then Bulk-Only: CBW (31 bytes, 0x87), data (0x96 or 0x87), CSW (13 bytes, 0x96).

**Emulator — `tools/srss-client/srusb.c`** (Linux, usbfs, no libusb), a separate program next to
srclient.
- Connects to the server on 7011 as the same terminal (`-n SN`), announces the DTU hubs
  and host storage devices, listens on 7777 (`termip` — its own 7011 connection address).
- Executes requests on the device via `USBDEVFS_CONTROL` and `USBDEVFS_BULK`. SET_CONFIGURATION,
  SET_INTERFACE and CLEAR_FEATURE(HALT) — with the corresponding ioctls.
- The device is disconnected from the host driver (usb-storage) and returned on exit or ejection.
- Configuration descriptor — like a DTU: bulk max packet 64, without SuperSpeed descriptors.
- Which devices are passed:
  - by default — those inserted after startup (a storage device — interface class 8);
  - `-a` — also already inserted ones;
  - `-d VID:PID|SERIAL|3-2` — only matching ones;
  - mounted on the host are not taken;
  - `-l` — list.
- Verified on the host with a server simulator (7011 and a 7777 client in Python): INQUIRY “General UDisk”,
  READ CAPACITY 15.7 GB, READ(10) sector 0 (FAT32, `55aa`), 64 KB in 3 ms. After exit the flash drive
  is back with usb-storage.
- Launcher (`srclient-launch.sh`) starts srusb via `sudo -n`, `SR_USB=0` disables it.

## Serial port (2026-10-29, `dtu-s8-serial.pcap` capture, `srser.c`)
The DTU port (Sun Ray 3, DB9) on the server — `$UTDEVROOT/dev/term/a` (`/tmp/SUNWut/units/IEEE802.<SN>/dev/term/a`,
owner — the session user), served by `utseriald`. The device exists even without a session on the terminal
(then the owner is root).
- **7011.** On connection the DTU sends: `device term=… bus=ser addr=0 nunits=1 termip=IP:7777 callme=dtu owner
  fda=no` and `unit term=… bus=ser addr=0 unitid=0 owner fda=no`. Each port open on the server —
  `allocate … bus=ser addr=0 unitid=0 owner=IP:PORT uid=0 lease=none`; the DTU answers with the same `device`/`unit`
  with `owner=… uid=0 lease=none`, after closing the 7777 connection — without an owner again (twice).
- **7777.** Each open gets its own server connection; “UT” messages: length [2], operation [4], data
  length [6], command [10], value [12] (u32):
  - `1002` — setting, response — the same header with value 0: `0001` speed (Solaris B-speed
    code: 9 — 1200, 13 — 9600, 14 — 19200, 15 — 38400, 18 — 115200), `0002` bits per character (5–8),
    `0003` stop bits (1, 2), `0004` parity (0 none, 1 odd, 2 even), `0006` RTS/CTS, `0007`/`0008` XOFF/XON
    characters, `0009` XON/XOFF, `000a` flush queues (1 receive, 2 transmit, 3 both), `000c`/`000d` raise/
    lower lines (TIOCM bits: 6 = DTR+RTS), `000e` — line state (4 bytes in the response; DTU without
    a connected device — 6), `000f` — wait for sending to complete (response after transmission);
  - `1003` — data to the port (length aligned to 4); the DTU returns the message as a whole (length — exact);
  - `1004` — read up to [6] bytes (0x400; message 1040 bytes with zeros): the DTU holds the request and responds when
    bytes arrive (`1004`, length, data; the line from the loopback arrived in pieces 8 + 8 + 2), empty response — release;
  - `1001` on close: `0b08` (no response), `0c08` — response with value `fff0fffc`, then the DTU releases
    the pending `1004` with an empty response.
  Open: settings, `000c 6`, `000e`, `1004`; close: `000f`, `0006 0`, `000a 3`, `000d 4`, `1001`.
- **Check on a DTU.** Loopback 2–3 on the DTU connector: the line sent by the server came back to the server — the port works.
  Null modem to an FTDI adapter on the host: no data in either direction, DTU lines not visible (the loopback at the
  end of the cable passes). The Sun Ray 3 port pinout could not be found: perhaps it is “crossed over”
  (transmit on pin 2) — check with a tester (transmitter idle −5…−12 V relative to pin 5).
- **Emulator** (`srser.c` in srusb): `-s DEVICE` (host tty) or `-s pty[:LINK]` (pseudo-terminal,
  default link `$XDG_RUNTIME_DIR/srserial`); the `SR_SERIAL` variable — same (launcher, window).
  `tcp:HOST:PORT` — TCP stream as a line (virtual machine serial port: libvirt
  `<serial type='tcp'>`, `<source mode='bind' host='127.0.0.1' service='PORT'/>`, `<protocol type='raw'/>`;
  libvirt's pseudo-terminal belongs to the qemu user and is unavailable to the emulator user), after a
  disconnect — connect again in 3 s. On Windows (srusb.exe) — `COM3`, a named pipe
  `\\.\pipe\NAME` (Hyper-V, VirtualBox VM port) and `tcp:` (see ui.md, “Windows”).
  Verified: a Solaris 10 VM (second port — `devfsadm -i asy`,
  `/dev/term/b`, ttymon `pmadm -a -p zsmon -s ttyb … ttyadm -l 9600 -d /dev/term/b -T vt100 -s
  /usr/bin/login`), on the emulator server as root `tip -9600 /tmp/SUNWut/units/IEEE802.<SN>/dev/term/a` —
  the VM login prompt, root login (exiting tip — `~.` right after Enter). While the port on the server is not
  open, the emulator reads and discards pseudo-terminal and TCP input, like a closed DTU port. Previously
  this input accumulated and on the next open arrived at the server all at once, before tip disabled device
  echo: the server returned it to the line, login on the VM took its own “Login incorrect” and
  “login:” for input (`login: login: login:` on one line, wrong password; host capture —
  `1003` with the VM text right after `allocate`), one of these opens hung on the server (tip without
  `connected`, the 7777 connection remained after tip exited).
  Server settings — in the device's termios, lines — TIOCMBIS/TIOCMBIC/TIOCMGET; echo of `1003` — when data
  is written to the port (a slow reader slows the server); for a pseudo-terminal “sent” — when the program
  has read everything (or does not read for 5 s), a flush does not touch data given to the program, output that nobody
  reads for 5 s is discarded (like a wire without a device). Verified with the test server: 10 and 40 KB of all
  values 0–255 in both directions (cksum matched; on the server `stty raw -opost -iexten -ixon` — otherwise Solaris
  eats ^V, ^S/^Q and changes line endings), slow and late reader, no reader (write
  completes), settings 19200 cs7 parenb cstopb crtscts and DTR/RTS on `/dev/ttyUSB0`.

## Host directory as a flash drive (2026-10-23, `tools/srss-client/vdisk.c`)
User's task: pass a directory into the session. Solution — a virtual USB flash drive in srusb, the FAT32 volume
is built from the directory on the fly (like QEMU vvfat), server writes are transferred back to the directory.

**Device and volume**
- USB: 1d6b:0104, manufacturer `srclient`, model `Folder`, serial `SRDIR` + 15 hex from
  `HOSTNAME:/absolute/path` of the directory (persistent: `usb-storage.tsv` rules can name the directory;
  the same path on another host — a different flash drive). Bulk-Only, SCSI: INQUIRY
  (RMB), READ CAPACITY(10/16), READ/WRITE(6/10), MODE SENSE without pages, REQUEST SENSE, the rest —
  ILLEGAL REQUEST.
- Disk: MBR, one partition 0x0C starting at sector 2048. FAT32, at least 65525 clusters: cluster 32 KiB up to
  8 GiB, then 64 KiB. Volume = data + 1 GiB free space, at least 2 GiB. FAT then
  0.25–0.5 MB, mounting on the test server — about 1 s.
- Label — directory name (A-Z 0-9 _ -), directory on the server `/rmdisk/USER/LABEL`.
- Boot sector, FSInfo, both FATs — in memory; directories (long names UTF-16, short
  `BASE~N`) — in the write layer; file data is read from the files themselves.
- Not included in the volume: directory symlinks, special files, files 4 GiB and larger, names with `\ / : * ? " < > |`,
  a trailing dot or space.
- **FAT time is UTC.** The server's pcfs (`mount ... timezone=-10800` from utdomount) writes UTC and shows times
  recorded as local 3 hours ahead.

**Server write -> directory**
- Writes go to the layer (an unnamed sparse file in `~/.cache/srclient`, cluster copied on
  first write). After 2 s without writes (or on SYNCHRONIZE CACHE, return, exit) the volume is parsed
  and compared with the previous tree:
  - matching — by first cluster (empty files — by name in the same directory);
  - renamed and moved — first to temporary `.srusb-move-N` in the directory root, then into
    place (order does not matter: moves, nested directories, name swaps);
  - deleted — from the end (contents before directories); a directory with host files that were not in
    the volume is not deleted;
  - new and changed files (different size or cluster not from their own file) — to a temporary
    `.srusb-w` nearby and renamed over, permissions kept, time from FAT.
  - Then file clusters point to host files again, the layer is freed (`PUNCH_HOLE`).
- Verified on the test server (root session): new file, append `>>`, `cp` of 250 KB and 5 MB, mkdir, move to
  another directory, directory rename, delete, Cyrillic — on the host after 2–4 s, checksums
  match. **No sync on the server is needed**: pcfs delivers data on file close (5 MB `cp` —
  4 s, about 1.3 MB/s; through a DTU — 190 KB/s). A file kept open for a long write may
  be delayed until fsflush (30 s); if needed — `sync` by a script on the server for `SRDIR*` flash drives
  (user's suggestion).
- Without a server: `srusb -T DIRECTORY IMAGE` (volume to a file: `fsck.fat`, `mdir -i IMAGE@@1M`), `srusb -S
  DIRECTORY IMAGE` (an image modified by mtools — like a server write, then transferred into the directory).

**Host directory changed -> server.** Investigation: can the server kernel be made to re-read the FAT?
- Experiment 1: the volume was rebuilt in place (new file of 1 cluster) — the server saw it, but only because
  the root directory had not yet been read after mounting.
- Experiment 2: another rebuild — the new file is still absent after 30 s: pcfs keeps the directory cached.
- Experiment 3: rebuild + UNIT ATTENTION 06/28 (medium changed) — the server sent no
  commands at all, there is nobody to notify; no file.
- After the experiments, a server write — `I/O error`: the in-memory pcfs FAT (read at mount time) and the volume
  diverged. Files would be corrupted the same way: pcfs would occupy clusters free in its old FAT.
- **Conclusion:** a mounted pcfs does not re-read either the FAT or already-read directories, and there is no
  signal for it. Only remounting works: srusb “removes” the flash drive and inserts it again
  (the same serial number) when the directory changed and the server has not written anything for 5 s (check every
  3 s, with 20,000 files — 15 s). On the test server: 8 s from change to mount, the new file and directory
  are visible, all checksums match.
- Cost: files open on the server and Nautilus windows of this directory are closed; unsaved changes in them
  on the server are not lost only if the program rewrites the file.

**Emulator window**: “Drives → Pass directory…” — a directory chooser dialog via zenity (without
xdg-desktop-portal: `GDK_DEBUG=no-portals`, otherwise the dialog is shown by the host session portal — on another
desktop); without zenity — path entry. Last directory — `folder=` in `srclient.conf`.
**Directory list** (`~/.config/srclient/folders.tsv`, path per line): a directory that has been passed at least
once stays in the list after restart as well. In the “Drives” menu and in the list by the icon — a section
“Directories on this computer” with the serial number (the window computes it itself, like srusb: FNV-1a 64 of
the real path — a usb-storage.tsv rule can be written in advance); click — pass / return
(on return — first the latest server changes). No directory (deleted, moved) — the item is
grey, “(no directory)”; remove from the list — “Remove directory from list”.
**Re-passing after emulator restart** (2026-11-05): a directory that was in the session when the
emulator exited (“Exit”, window close) or crashed is passed again automatically on the next start (the line
`+/path` in `folders.tsv`; the old format is read as before). The check mark is cleared when the directory
is returned: by click, by the server (end of session), on server change — and when the directory no longer exists.
Verified on the test server: the emulator exited via “Exit” with an open root session and was started again —
the session is the same, the directory is mounted after 10 s. Starting at the login screen: the directory is passed, but on login
the test server's flash-drive mount handler does not mount it (approval — only when
inserted into an open session; likewise a flash drive inserted into a DTU before login) — after login untick
and tick the checkbox again.
`SR_USB_PORT` — srusb port for a second client on the host. srusb command `replug 0|1` — without
reconnecting (for experiments).

**End of session** (logout, card eject): the server unmounts the drives and closes the 7777 connection,
and on the next login (and on card return) does not mount them by itself — with a DTU the flash drive is inserted
again (verified on the test server, 2026-10-23). srusb: the connection serving the device is closed and no other arrived
within 3 s — the device is returned (flash drive — to the host, directory — list without a check mark), message
“not in session — pass again”. Previously the check mark remained with the drive unmounted.

**Drive speed (2026-11-05, test server, 7777 exchange recording).** `dd` on the raw device of the
directory (`$UTDEVROOT/dev/rdsk/disk1p1`, 16 MB): read 7.5 s, write 8.4 s — about 2 MB/s in both
directions, so writing is not the issue. Each SCSI command is exactly 2 KB (CBW `dCBWDataTransferLength
0x800`, READ(10) for 4 sectors): CBW -> response, data request -> 2 KB, CSW request -> CSW — three
exchanges per 2 KB, each waiting for a response. srusb responds in 18 µs (median), the server to a response — in 185–500
µs: the emulator accounts for about 6 % of the time, the rest is the server. Command size is set by utstoraged:
LUN buffer = max(block size, 0x800) (`uts_get_media_params`, constant `0x800` in `sub $0x800,%eax`),
`uts_do_rw` splits the kernel request (up to maxphys, 56 KB) into pieces of this buffer; 7777 messages are anyway split
by 0x800 separately (`ut_bulk_send`/`ut_bulk_receive` — the DTU limit). Experiment: constant 0x800 -> 0x10000
(SRSS 4.0 utstoraged file, offset 0x1365e: `00 08 00 00` -> `00 00 01 00`) — commands of 56 KB
(maxphys), reading 16 MB 3.1 s, writing 3.5 s (5.2 and 4.7 MB/s, 2.4 times faster), data reads
back correctly; on a DTU it should speed up the same way (fewer CBW/CSW exchanges), not verified. The emulator cannot speed it up:
the fix is server-side.

**Drive icon blinks** (srusb -> window: `act SYS io|sync|replug|idle` on state change):
green — data exchange (last 0.6 s), for a directory orange — session changes have not yet been
transferred or fewer than 5 s have passed since the write (host changes are not checked yet), reconnecting
(flash drive removed, server has not opened it yet). A normal flash drive — only green. In the icon tooltip —
what is happening. Verified on the test server: mount and read — green, server write — orange
for about 5 s, host change — orange for about 3 s; at rest there are no polls, the icon does not blink.

**Changed on both sides** (test 4.10): a file was changed on the host after the volume took it (size,
mtime with nanoseconds, inode — `vd_hstat`), and the session also changed it — the host file is not touched,
the session version — next to it as `NAME.from-session`, the flash drive reconnects; deleted in the session but changed
on the host — not deleted. Previously the session version silently overwrote the host edit.

**One directory — one drive** (tests 4.11, 4.12): `flock` — exclusive on the directory, shared on all
parent directories (held while the directory is passed). Not passed: the same directory, a directory
inside a passed one, a directory containing a passed one — both in this srusb and in another one (another
emulator on the host); message “passed already…”. Sibling directories — allowed.

## Testing for abrupt environment changes (2026-10-23, `test-plan.md`)
Found and fixed (besides what is described above):
- the directory disappeared during transfer — changes wait for it for 30 s, then “NOT saved” (previously — silently
  lost); unreadable files and names differing only by case — not in the volume; chmod —
  reconnect;
- srusb exited — restart in 2 s, passed directories are passed again; normal shutdown
  (signal) — srusb reports `exit`, the window does not say “changes lost” and passes the directories again;
- **the window froze while connecting to the server**: `connect()` to 7009 was blocking — with an address without
  an ARP reply the window stood for 3 s out of every 6, with SYN loss behind a router it would stand for about 2 min
  per attempt. Now non-blocking, timeout 10 s;
- unknown server name at startup — the client exited; now the window works, the name is tried
  every 3 s (the network may not be up yet);
- write error on 7009 (server reset the connection at the moment of a card event) — the client exited
  (`die`); now it reconnects, as on connection close;
- long paths: the srusb command was assembled in 300 bytes (a directory with a long Cyrillic path was silently
  truncated), `srclient.conf` was read in 300-byte lines (the saved directory was truncated, on
  rewrite a tail remained) — larger buffers, a directory path longer than 599 bytes is not passed (with a
  message), overly long lines in `cards.tsv`, `folders.tsv`, `srclient.conf` are skipped
  entirely;
- `cards.tsv` unreadable (permissions) — previously treated as a first run and the list could be rewritten
  with one card; now a first run is only when the file does not exist;
- **clipboard paste did not stop**: the queue kept typing after card ejection — into the login window
  or someone else's session; it could not be cancelled (100 KB mixed Latin/Cyrillic — about
  35 h: each session layout switch waits 2.5 s for GKB). Now pasting is stopped by the
  key (Esc), card, new session (connInf), 7009 disconnect; at the start — “Paste: N characters
  (Esc to stop)”, on stop — how many were not typed;
- two clients with the same SN on a host endlessly took the terminal from each other (every 4 s), their srusb
  fought for the port — now `flock` on `$XDG_RUNTIME_DIR/srclient-SN.lock`: the second opens a window
  with the message “terminal is already running on this computer” and does not connect;
- volume label from a Cyrillic directory name — transliteration (“Документы” -> `DOKUMENTY`,
  previously — Latin letters and digits only: “каталог 7” -> `/rmdisk/root/7`);
- a long directory path stretched the menu wider than the window — in the menu and tooltip the middle of the path — “…”
  (first 24 and last 36 characters).

No crashes or issues: 1.1 (no SRSS, unreachable address, unknown name), 1.2, 1.3, 1.7 (client
frozen for 60 s — the server did not break the connection, work continued), 1.8, 1.9 (garbage, binary data,
lines of 5000 bytes, 200+ cards), 2.1, 4.1, 4.2, 4.4, 4.6 (`odd`), 4.7 (server filled the volume:
ENOSPC, 1 GiB on the host intact), 4.9/2.6 (session left in the middle of a 1.2 GB write: what arrived — on the host, the drive
returned), 4.14 (case-only rename; a name longer than 255 bytes pcfs itself cannot create),
5.1, 6.1, 6.2, 6.4, 6.5. Server write speed into the directory — 1.5–3 MB/s (analysis below, “Drive
speed”).

**Second pass (2026-10-23 evening).** Found and fixed:
- **1.5, 1.10 — server change, “Exit”, window close with passed drives**: srusb
  exited immediately, the session write was lost (on the host — a 0-byte file). Now the drives are first
  returned, as when the check mark is cleared (we wait for the session to finish writing: SRSS cuts off drive I/O
  as soon as the terminal leaves the server), then switch or exit; retry — immediately;
  no longer than 10 min. Verified: 5 MB appended, cksum matched;
- **4.3 — directory replaced by a file** (or disappeared within 3 s of reconnect): the volume was built from what
  was at the path, “reconnected”; now — “directory no longer exists — returned”. A disappeared
  directory no longer comes with “changes — in directory” (this overwrote “session changes NOT
  saved”);
- **4.5 — file on the host appended continuously** (log): the drive reconnected every 5 s,
  the server did not see it almost all the time; now — after a pause of one scan (3 s), and with continuous
  changes — once every 60 s. While it grows — the server sees the previous copy; afterwards — cksum matched;
- **4.8 — no space for the write layer on the host** (tmpfs 20 MB): the server gets a write error, what fits goes
  into the directory (cksum matched what the server sees); added warning
  “session write rejected — no space”;
- **5.4 — srcopy larger than the screen** (1 MB — a window of 2730 lines with a 900-line screen) silently did not copy; now
  refused with a limit (1280x900 — 314868 bytes). 10 KB, 300 KB, binary data — cksum matched. With
  a locked screen srcopy does not work (the lock window is on top) — described in srcopy.c;
- **two emulators on a host and one physical drive**: the second srusb took the interface from the first
  (`USBDEVFS_DISCONNECT` detaches someone else's usbfs too), exchanges — EBUSY; now “busy by another program
  (name, pid) — not passed”;
- **srusb messages were in English** in the Russian window — now `note KEY` + NOTES table in srui.c;
- **important messages were overwritten** by following ones (the status line holds one message) — now
  warnings are red, 10 s, normal ones are shown afterwards.

No issues: 1.4 (server reboot during a write: the 10.9 MB that arrived are on the host without zero
sectors, the client waited for the server), 2.2 (card change during password entry and login — typing
is cancelled), 2.3 (removal of an inserted card — ejected; an unregistered card in the
`optional` mode — login window, not “no access”), 2.4 (card during 7009 reconnect and permission change — the latest is
applied), 4.13 (`kill -9 srusb` during a write: restart in 2 s,
the directory is passed again, what was not transferred is lost — with a warning; server alive), 4.15 (directory on a
host flash drive, flash drive removed: wait 30 s — came back — changes transferred; did not come back — “changes
NOT saved”).

**Manual part with the user (2026-10-23).** 3.2 — a flash drive pulled from the host in the middle of a copy
(“respond” mode: 89 MB lost, server alive; Nautilus did not show an error) and right after the copy
(default mode — disappears immediately, as on a DTU: file intact, server alive); the mode is now a setting.
3.3 — 20+ clicks: the state matched the server; the check mark now shows the intent (returned —
cleared immediately, “waiting for the session to finish writing”). 3.4 — flash drive mounted on the host: unmount via
`gio mount -u` (Thunar leaves the directory; after udisksctl it showed an empty one), then udisksctl; busy
(`fuser -m`) — refusal immediately with program names, Thunar stays.
3.5 — two flash drives, the second removed while copying to the first: copy intact (cksum), server alive.
3.6 (Harsky8): ro rule — mounted `read only`, write rejected; deny — not mounted
(window in the session; retry: untick/tick the check mark — `decision ... mode=deny`, not mounted), the emulator
still says “passed” (the server decides); without a partition table and without a filesystem —
“Failed to connect drive” (pcfs on p0), server alive; FAT on the whole disk without partitions —
mounts on p0, writing works. Flash drive returned: MBR, FAT32 64 KB, label Harsky8.
3.7 (Harsky8 mounted in a root session): removed and inserted within a second (host kernel 23:43:24 —
disconnect and a new device). Emulator: one del, one dev — no “ghost”; auto-pass after 3 s.
server: remove → unmounted (23:43:23), insert 23:43:28 → mounted again (disk4p1, rw) in 2 s;
one mount point, no old directories in /rmdisk/root, utstoraged alive, no cores. First run
(flash drive on the host, not in the session; 2 s break) — equally clean.
3.8 (Hitachi-LG DVD drive, ISO9660 disc): the tray does not open with the button while the disc is mounted
(PREVENT MEDIUM REMOVAL from sd — like on a DTU); eject — `utdiskadm -e` (standard), then an eject command
and “Scripts → Eject drive” were made on the server (monitoring of the storage service).
root (global zone) and user1 (level0): eject — tray opened, icon removed; tray with the disc
closed — mounted in 2 s; drive removed with a mounted disc — unmounted, icon and
point removed, watch finished, utstoraged alive. Found along the way: test -e is absent from Solaris /bin/sh
(watch crashed), a zone user's session was identified as global (sess_find fix 23.10),
Nautilus does not see the scripts directory created during the session (setup puts it in advance).
Ejecting the flash drive (Harsky8, user1, level0): “Scripts → Eject drive” — window “can be removed”,
icon removed; terminal in ~/Flash — “busy … (bash)”, flash drive mounted; after cd — disconnected.
The program list was initially empty — two Solaris traps (tr, sed without a newline).
2.5: on the host — Gemalto GemPC Twin (08e6:3437) and OMNIKEY 3x21 (076b:3031); connection, card in the reader,
virtual card change (user1 -> root -> user2 …) at the same time, reader disconnect with a card: the emulator
and srusb — same PIDs, sessions on the server intact, no cores; pcscd — “Card absent or mute” on unplug (normal).
Readers in the menu were then only in the mock-up; since 9a89244 — real (host PC/SC), see “Cards from host readers”.
6.3: host monitor 1920x1080 -> 1680x1050 -> 1920x1080. Before the fix the emulator did not notice (Xlib keeps
the screen size from connection) — “Screen: …” was stale; now root ConfigureNotify: full screen
reconnects at the new resolution, but the SRSS session stays in its own (1600x900, “started with another
resolution”) — the emulator returns to it, the remainder is black. New resolution — for a new session.
Chaos 30 min with the user (2026-10-24 01:29–02:02): test client 00c2, user3 session (level0, card
…c003), directories small and nest; prompts — DBus notifications (10: flash drive remove/insert, card into reader,
reader disconnect/connect, quiet periods). The emulator and srusb did not crash (srusb was killed by chaos several times —
restarted), ASan/UBSan silent; fsck-pair: small OK 66, nest OK 6/12 — in all quiet periods; server
afterwards: no mount points and solution files, utstoraged alive, no cores. The flash drive at user3 was mounted 12 s
after insertion. Two directory mount errors (I/O error) — the directory was released during mounting
(chaos race, no consequences). Along the way chaos.py was fixed: -l is mandatory (by default it read the user's
emulator log — integrity checks were skipped), and non-UTF-8 names in the log and output.
Do not include the odd directory in chaos — its differences are by design (names invalid in FAT).

Chaos 2 h (2026-10-24 02:19–04:20, `chaos.py`, client 00c2, user3 on the test server, without the user): 2335
actions — host 507, card 367, server 284, pass 253, release 193, folder 176, res 148, type 137,
full 96, freeze 96, kill 14 (srusb -9), quiet periods 21 with fsck-pair. The emulator did not crash, ASan/UBSan
silent, no cores on the server, fsck-pair small/nest — 42 of 42 OK. Afterwards — the `* user3 rw` rule was removed.
We do not refine the failure text for an unpartitioned flash drive (user's decision): the emulator passes
the drive as is, and what to do with it is decided by the server; it may learn to handle such drives itself.

## Settings requirements (user, 2026-10-22)
- A hardware DTU has special key combinations that open the terminal's own settings windows (IP
  address, server address, etc.). According to Sun Ray documentation (not verified on our DTU): Stop+M (on
  non-Sun keyboards — Ctrl+Pause+M) — settings menu (firmware OSD), Stop+N — MAC/network.
- We need the same for two modes:
  1. **classic application** (window) — settings are more convenient from the application's normal menu;
  2. **full-screen mode in a VM** — invoking the settings window with a special combination, like on a DTU.
- Also there — what the hardware client does not have (it has a card reader and a card): **virtual card menu**
  (create, delete, type, etc.; possibly — passing through physical cards). Details — later.
- Currently (launcher on the host) there are no settings: server, SN — `SR_SERVER`, `SR_SN` variables (without it SN —
  its own for each terminal network of the host, see ui.md)
  `srclient-launch.sh`; card — `-c TYPE.ID` option, layout — `-k`, size — `-g`.

## Further work (list of 2026-10-22; what is open now — `state.md`)
0. **Layout and clipboard synchronization** (user, 2026-10-22):
   - session layout (GKB, Alt+Shift_L -> layout script) follows the host XKB group: the client tracks
     the expected session layout (switching — Shift_L while only Alt is held; GKB catches exactly
     Alt+Shift_L, not with Ctrl) and on mismatch (XkbStateNotify, FocusIn) sends Alt+Shift_L itself —
     when the keys are released. The client does not know the session layout after reconnect (the session may
     remain in ru) — **Ctrl+Alt+Shift+K**: “session layout differs”, the client aligns. When
     the screen is locked, switching does not get through (xscreensaver holds the keyboard); `-L` — no
     synchronization. Verified on the test server (user2): EN/RU on the panel follows the host;
     **Lock and password (2026-10-23, user1 on the test server):** while the screen is locked the client sends
     host layout switches (Alt+Shift_L), GKB does not receive them — client model “us”, session “ru”, the password
     is typed in Cyrillic and does not match. Xsun without XKB: GKB changes the key table (`xmodmap -pke`:
     ru — `keycode 16 = Cyrillic_a Cyrillic_A f F`, us — `keycode 16 = F`); Mode_switch — right Alt
     (keycode 237 = HID 0xE6 + 7; also Control_L/R in the same mod4). **To unlock: type the password while
     holding right Alt (AltGr)** — Latin in both tables (verified on a root session: without AltGr
     the password did not match, with AltGr — unlocked); after login — Ctrl+Alt+Shift+K, if the panel
     shows the wrong layout. Diagnostics: `tools/srss-client/xkbstate.c` (built on Solaris 10,
     on the server `DISPLAY=:N XAUTHORITY=/var/dt/A:N-… xkbstate`) or `xmodmap -pke`.
     **Solution (per user suggestion):** on a locked screen the session always uses the English
     layout — a session script on the server: watches
     `xscreensaver-command -watch`, on LOCK saves the Russian table and sets the Latin one (codes 11–63,
     columns 3–4), on UNBLANK restores it. Verified on the test server (user1): locked while in Russian, password
     typed normally — matched, after unlock Russian again. xscreensaver 4.05 before the first blank
     responds to `-time` with “no saver status” — wait via `-version`.
   - **paste into the session Ctrl+Alt+Shift+V**: the host CLIPBOARD (otherwise PRIMARY) is typed with keys:
     Latin and ASCII — by US, Cyrillic — by ЙЦУКЕН (the server's ru table); the client temporarily switches the session
     layout (only at boundaries, symbols shared by both — without switching) and waits 2.5 s (GKB ->
     layout script -> programs re-read the table), at the end — back to the host layout. Verified on the test server:
     “Привет, Мир! 123 @#$%^&*() [x] {y} <z> ~ | ё Ё СЪЕШЬ” — exactly. The same 2.5 s — after any
     switch (synchronization on returning to the window, user's Alt+Shift; `SR_LAYOUT_WAIT`, s):
     otherwise pasting right after synchronization types the first letters in the old layout (at the user's
     “ТЕСТ тест…” -> “NTСТ тест…”). AltGr (Mode_switch) is not suitable for Latin in ru: VTE takes
     it for Meta;
   - **from the session to the host — `srcopy`** (tools/srss-client/srcopy.c; on the server — srcopy in PATH,
     built on Solaris 10): `command | srcopy` or `srcopy` (PRIMARY selection, `-c` — CLIPBOARD) for 2 s
     shows a window (in the center: at 0,0 it is covered by the TX bar — no Expose), whose pixels (R,G,B)
     carry “SRC” “LIP”, length, checksum and bytes (128 pixels per row). The client draws the pixels without
     loss (compressed commands are not declared), sees the marker in a6, reads data from the frame buffer, verifies
     the checksum and becomes the owner of the host CLIPBOARD and PRIMARY. Verified on the test server: `(ls /; echo
     "Результат: тест 123") | srcopy` — 123 bytes, Cyrillic intact. On a DTU — a colored strip for 2 s.
     Not yet part of the server installation — the binary was placed on the test server manually.
1. ~~Window and live input~~ — srclient.c; ~~direct write to XImage~~ (32 bpp), ~~full-screen mode~~,
   ~~window size~~ (“Screen” menu). Remaining: XShm.
2. ~~b1~~ (sound), ~~microphone~~ (2026-11-05). Remaining: `cb` (status fields), `c4` epoch (currently 1).
3. ~~Sound~~, ~~smart card~~, ~~USB~~ (srusb), ~~video~~ (a7).
4. DTU recordings — as needed (the user is ready to do a couple of sessions on the hardware client).
