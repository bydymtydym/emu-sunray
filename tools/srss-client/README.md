# Sun Ray software client (research)

**English** | [Русский](README.ru.md)

Protocol details and work progress — `docs/srss-client/notes.md`.

- `srclient.c` — client in C/Xlib (X window, keyboard, mouse, cursor, retransmission of lost packets, sound):
  - Debian: `cc -O2 -o srclient srclient.c $(pkg-config --cflags --libs xft) -lX11`
  - Solaris 10 (Sun Studio): `/opt/SUNWspro/bin/cc -O -DNO_UI -o srclient srclient.c
    -I/usr/openwin/include -L/usr/openwin/lib -R/usr/openwin/lib -lX11 -lsocket -lnsl` — without the
    application window (menu, status bar — `srui.c` only for Linux: ifaddrs, Xft); verified
    2026-11-05: builds, the pseudo-MAC is selected over the network (`terminal 080020… (HOST 192.168.122.0/24)`)
  - launch: `srclient [-g WxH] [-n SN] [-c TYPE.ID] SERVER[,SERVER…]` (SN — 12 hex, the terminal's “MAC”, each
    client has its own; `-c MicroPayflex.000031db0000010a` — inserted smart card; `-a FILE` — sound:
    48 kHz, 16 bit, machine byte order; Linux: `-a /dev/stdout | aplay -f S16_LE -r 48000 -c 1`,
    Solaris: `-a /dev/audio`)
  - server group (SRSS failover group): server redirection to another server in the group
    (`redirectInf`: this terminal's or card's session is there, or the load there is lower) works as
    on a DTU; several comma-separated servers — the first one and standbys (like `AuthSrvr` and `AltAuth` in DHCP):
    server silent for 50 s or refusing connections — the next in the list; a single server is set and it
    does not respond — a server on the same network that announces itself (the window hears them; a DTU searches
    by broadcast). USB forwarding (`srusb`) moves to the new server along with the terminal.
    `SR_PCSC=0` — do not poll the host's card readers (several clients on one host:
    a busy reader delays startup)
- `srclient-launch.sh` — launch on the host against a test server (“Sun Ray” desktop shortcut):
  builds the client when the source changes, sound — to paplay, microphone — from parec (while the session is playing sound;
  another command — `SR_MIC`), log — `$XDG_RUNTIME_DIR/srclient.log`;
  in the window: Ctrl+Alt+Shift+C — card, Ctrl+Alt+Shift+V — paste host clipboard (by typing), Ctrl+Alt+Shift+K —
  adjust the session layout (it follows the host layout), Ctrl+Alt+Shift+F — full screen,
  Ctrl+Alt+Shift+M — menu (shortcuts are changed in: “Keyboard → Shortcuts…”); an address on the terminal network is required: `sudo ip addr add 192.168.14.250/20 dev term_test`
- `srclient-win.sh` — srclient for Windows (7 and newer, x64; `srwin.c` window instead of `srui.c`): build
  with MinGW-w64 on Linux (`apt install gcc-mingw-w64-x86-64 gettext`), `srclient-win.sh [DIRECTORY]` —
  `srclient.exe` (static, no DLLs), `locale/`, `doc/` (default `build/srss-client-win`),
  the directory is copied as is. Launch: `srclient.exe [SERVER]` (if none — server from settings or
  it will ask); settings, cards (`cards.tsv`) — `%APPDATA%\srclient`; readers — `winscard.dll`;
  storage, directories, and RS-232 — `srusb.exe` (flash drives — with administrator rights, RS-232 — COM port,
  `\\.\pipe\NAME`, `tcp:HOST:PORT`). Debug channel — `-D tcp:PORT`
  (127.0.0.1; `srctl.py -s tcp:PORT`). Details — `docs/srss-client/ui.md`, “Windows”.
- `srusb.c` — forwarding of host flash drives and USB drives into the session (TCP 7011/7777, like DTU USB ports; Linux,
  usbfs; Windows — `srusbw.c`, SPTI, built by `srclient-win.sh`): `cc -O2 -o srusb srusb.c`; `sudo srusb -n SN SERVER` — devices inserted after launch,
  `-a` — also those already inserted, `-d VID:PID|SERIAL|3-2` — only these, `-l` — list. The shortcut launches it
  itself (`SR_USB=0` — without it).
  - `vdisk.c` (included in srusb) — a host directory as a flash drive: `-f DIRECTORY`, in the window “Storage →
    Pass a folder…”; changes in the session are returned to the directory, changes on the host — the flash drive
    reconnects. Without a server: `srusb -T DIRECTORY IMAGE`, `srusb -S DIRECTORY IMAGE`. Details —
    `docs/srss-client/notes.md`, “Host directory as a flash drive”.
- `srser.c` (included in srusb) — terminal serial port: `-s /dev/ttyUSB0` (host port) or
  `-s pty` (pseudo-terminal, symlink `$XDG_RUNTIME_DIR/srserial`) or `-s tcp:HOST:PORT` (TCP stream — for example,
  a virtual machine's serial port); on the server — `$UTDEVROOT/dev/term/a`. Windows (srusb.exe):
  `COM3`, `\\.\pipe\NAME` (virtual machine port), `tcp:HOST:PORT`.
  In the window — the “RS-232” menu (detected ports, manually added, disabled), without a window — `SR_SERIAL=…`.
  Details — `docs/srss-client/notes.md`, “Serial port”, and `docs/srss-client/ui.md`, “RS-232”.
- `sr_client.py`, `srproto.py` — Python prototype (frame in PPM, input per the `SR_SCRIPT` script).
- `srcopy.c` — copying from the session to the host clipboard (via window pixels): `command | srcopy`, `srcopy`
  (selection), `srcopy -c` (CLIPBOARD); build on Solaris 10, install on the server into a directory from PATH.
- `replay_server.py` — server simulator: authentication on 127.0.0.1:7009 and streams from a capture
  (`replay_server.py CAPTURE PORT[,PORT] [SPEED] [FROM_SECONDS]`, client — `srclient 127.0.0.1`);
  ports joined by `+` follow one another from the same address — a new server on the previous server's port (`dtu-s6.pcap 41778+41058 6`: session, then login screen).
- `probe_auth.py` — authentication only; `pcapdump.py`, `replay.py` — tcpdump capture parsing (`pcapdump.py CAPTURE usb` — USB 7777 messages).
