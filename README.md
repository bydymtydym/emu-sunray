# emu-sunray — Sun Ray software terminal

**English** | [Русский](README.ru.md)

A program that works as a Sun Ray terminal (DTU) against Sun Ray Server Software 4.0:
an X11 window (Linux; the window also builds on Solaris 10 — without storage and RS-232) and Windows (MinGW-w64, without storage and RS-232), keyboard and mouse, cursor, sound and video, microphone,
smart cards (virtual and from PC/SC readers), USB drives and host directories as terminal flash drives,
clipboard in both directions.

## Contents

- `tools/srss-client/` — emulator (description and build — `tools/srss-client/README.md`):
  - `srclient.c` (with `srui.c`, `srpcsc.c`) — client: protocol, window, menu, status bar, cards;
  - `srusb.c` (with `vdisk.c`) — forwarding of USB drives and host directories into the session;
  - `srcopy.c` — for the server: copying from the session to the host clipboard;
  - `icons/*.xpm` — window and status bar icons (included at build time, `mkicon.py` — window icon);
  - `srclient-launch.sh` — launch on the host (build, sound, srusb);
  - `srwin.c`, `srclient-win.sh` — Windows window and build (MinGW-w64);
  - `doc/dtu-codes.*.html` — DTU error codes (opened from the “?” menu);
  - Python prototype and capture parsing, `chaos.py`, `fsck-pair.sh`, `watch.sh` — tests.
- `tools/srss-server/storage-xfer.sh` — for the SRSS 4.0 server: terminal storage 2.4 times faster
  (SCSI commands up to 56 KB instead of 2 KB; a patch to utstoraged).
- `tools/pmatch.sh` — host processes by command line; `tools/telnet.exp` — commands on the server
  over telnet (for tests).
- `docs/PROTOCOL.md` — Sun Ray protocol (SRSS 4.0) from the terminal side; `docs/CLIPBOARD.md` — clipboard
  exchange host ⇄ session (typing, srcopy); `docs/STORAGE.md` — storage and directories, permissions on the
  server, speed, and the utstoraged patch.
- `docs/srss-client/` — `state.md` (where we left off: done, verified, open), `notes.md`
  (protocol and progress), `ui.md` (window), `test-plan.md` (test plan).

## Quick start (Debian)

```sh
sudo apt install build-essential pkg-config libx11-dev libxft-dev pulseaudio-utils zenity
SR_SERVER=192.168.0.1 tools/srss-client/srclient-launch.sh
```

A direct route to the server's terminal network is required (an address on that network on the host). The build is
in `build/` (not in git).
