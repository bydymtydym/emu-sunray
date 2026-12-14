# Work state — snapshot for continuation (2026-11-12)

**English** | [Русский](state.ru.md)

Protocol — `docs/PROTOCOL.md`, work history and experiments — `notes.md`, window — `ui.md`, tests — `test-plan.md`.
This file is where we left off: what is done, where it has been verified, what is open. Update it when stopping.

## Done

- **srclient** (Linux X11, Solaris 10 — the window builds with gcc and Xft from `/usr/openwin`, Windows 7+ x64 —
  MinGW-w64): screen (a2–a6, a9), video a7 (mplayer tsrt), sound b1, microphone b2/c9 (parec, `/dev/audio`,
  waveIn), keyboard and mouse, syncing the session layout with the host, clipboard paste by typing, from the
  session — `srcopy`; smart cards: virtual (`cards.tsv`) and from PC/SC readers (adapted — by
  number, or as is); menus, status bar with icons, shortcuts, translations (`po/`),
  debug channel `-D` (`srctl.py`).
- **srusb** (Linux usbfs, Windows SPTI): host flash drives and USB CD/DVD drives, host folders as FAT32 flash
  drives (`vdisk.c`, session writes — back to the folder), RS-232 (`srser.c`: tty, pty, `tcp:`, COM,
  named pipe).
- **Server:** `srcopy.c` (installed manually), `tools/srss-server/storage-xfer.sh` (drives 2.4×
  faster).

## Verified

- Against Solaris 10 + SRSS 4.0 (test servers and the original SRSS on Solaris 10 8/07): everything listed.
- Debian 13 (the main host and a second computer), Windows 10 22H2, Wine 10, Solaris 10 (the window).
- Testing under abrupt environment changes (`test-plan.md`), 2 h chaos — no crashes, ASan silent.
- Server in a regular network (not the terminal network): the server has an interface in that network, `utadm -L on`, the terminal
  connects to the server address directly. Do not expose the SRSS terminal network (its DHCP) to the common network.

## Latest

- 2026-11-12 — **server group (SRSS failover group)**: the terminal follows a server redirect
  (`redirectInf` → connects to `authipa:authport` with `cause=redirect`, `firstServer`, `realId`,
  `realType`, `roamInitiated` and the `redirectProps` properties — like a real DTU, verified against SRSS 4.0 logs);
  a list of servers on the command line (`SERVER,SERVER…`), the server goes silent for 50 s —
  reconnect, refuses — the next one; with one server given — a server in the same network from the
  announcements; `srusb` moves with the terminal; `SR_PCSC=0` — no host readers.
  Verified on a group of three servers (six clients on one host): `utswitch -t` — return to an
  open session on another server (that session's lock screen) and moving to a less loaded one;
  "freezing" the main server — clients moved after 50 s + one attempt to the next servers in the list; a client
  with a single (unreachable) server found another one via announcements; a single server — 8 logins/logouts
  without failures. Windows: builds, not tested on a machine. Description — `docs/PROTOCOL.md`, "Server
  group".
- 2026-11-11 — **black screen after logging out of the session** (once per ≈ 300 logouts in login/logout cycles:
  532 — port 40147, 530 — 41121): the new Xsun took a UDP port of an earlier one whose entry was still in
  `conns[]` (8 slots, the oldest is evicted) — `udp_io` took the stream for the old connection:
  packets whose numbers started over were discarded as late, `startup()` was not sent, input
  went to the previous server; fixed by restarting the client. Fixed: a stream on a familiar address with
  a zero round echo (the server has not heard us yet) after a non-zero one — a new server, the entry is reset
  ("connection from port N: a new stream on the port of an earlier server"); the terminal no longer sends
  round 0. Verification — `replay_server.py dtu-s6.pcap 41778+41058 6` (ports joined with `+`: two Xsun
  streams from one address, the session and then the login screen): the old client stays on the session image,
  the new one draws the login screen — the snapshot matches the reference one (stream 41058 separately). Live (evening
  11.11, three test servers, ≈ 300 session logouts): three such events (ports 41682, 40258,
  40363) — the client kept working, login cycles were not interrupted.
- 2026-11-10 — **Payflex card** (Sun, for Sun Ray, 370-4328-01; ATR `3b6900002494010201000101a9`):
  emulated with its own ATR (EMU in srclient.c), the first type (default) in "Create a virtual card";
  verified on the test server and with a real card in the host reader (server — `Payflex-All.cfg`, token
  `Payflex.NUMBER`). "Copy the inserted card to a virtual one" now produces the same token for Payflex.
- 2026-11-05 — Windows (srwin.c, srusbw.c), microphone, translations, XPM icons, window on Solaris 10,
  one pseudo-MAC per host, folders back in the session after a restart.

## Open

- Protocol: LZ packet compression, compressed Xsun commands (b3–b5, bb, ba, ad/bf — order: text, bb, ba,
  ad/bf; verification — `replay_server.py` on a recording with them), `cb` fields, `c4` epoch (currently 1), DHCP
  parameters of Sun Ray, firmware update, DTU OSD menu; XShm for network output.
- Cards: eToken (`eTokenPro_all.cfg`, GET DATA `00ca0181`) is not emulated (no card); PayflexHID —
  emulated with the MicroPayflex ATR; contactless — UID as MicroPayflex, not verified with a card.
- Not verified on a hardware DTU: Ctrl+C with the session in the Russian layout (the emulator types "с" —
  is this what the session does?); `storage-xfer.sh` with a flash drive and CD/DVD; Sun Ray 3 RS-232 pinout (via
  a null modem there is no data, a loopback on the DTU works — check with a tester, transmitter on pin 2 or 3).
- Windows: physical COM adapters (deferred by the user); redirect and server list
  (2026-11-12) not tested on Windows — build only.
- Server group: the window has no "server list" menu item (command line only); after the first
  server returns, the client does not go back to it on its own (same as a DTU — until a redirect or refusal).
- `srcopy` is not part of the server installation; the debug `type` (srctl) lost digits — investigate.
- Minor: `strncat` warning in `srusb.c` (hd_pass); `tools/srss-client/__pycache__/` is not in `.gitignore`.

## How to continue

- Build and run — `tools/srss-client/README.md`; the launcher (`srclient-launch.sh`) rebuilds the window
  and srusb itself when the sources are newer (`SR_SERVER` — the server).
- Test instance next to the working window: its own `HOME` (otherwise shared `cards.tsv`, `srclient.conf`), its own
  SN (`-n`), `SR_USB=0` or its own `SR_USB_PORT`, a build with `-DNO_PCSC` (otherwise a card from the host reader
  goes into the test terminal's session on its own), a short `-D` path (a Unix socket — up to 108 bytes), the window in Xvfb.
  Sessions left over from tests on the server — `utsession -p`, `utsession -k -t TOKEN`.
- Testing without a server — `replay_server.py` (DTU recordings), without a screen — Xvfb + `srctl.py shot`.
