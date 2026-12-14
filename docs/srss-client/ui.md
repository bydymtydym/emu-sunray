# Window of the software client: remarks and decisions

**English** | [Русский](ui.ru.md)

The user's remarks of 2026-10-23 on the first version of the window (menu and status bar, commit
811f749). Worked out on the mockup `srclient -M`: the same window code (`srui.c`) with made-up
servers, drives, readers and cards, without a network. What is approved works in the program at once,
nothing to port.

## Window

- [mockup] Title: `Sun Ray DTU emulator 08:00:20:fe:00:a0 — ts-a` (the terminal number — from the status
  bar). The name is subject to approval.
- [mockup] Window icon (`_NET_WM_ICON`) — the same as the launcher's: "computer" from the Tango theme (CC0), `icons/srclient-N.xpm` from `mkicon.py`.
- [mockup] Card icon: white, gold contacts, grey frame (no card — dashed).

## Menu

- [mockup] "Terminal" -> "DTU".
  - List of available servers with a selection, "Another server…".
  - Reconnect, exit.
- [mockup] "Clipboard" -> "Keyboard": "Pass the clipboard to the session", "Get the clipboard of the session…" (a hint about srcopy), synchronize the layout, fix the layout.
- [mockup] "Cards":
  - virtual cards;
  - physical readers of the host: pass a card from a reader (a choice if there are several readers),
    copy the inserted card to a virtual one (for cards without a crypto processor that give only a
    number).

## Status bar

- [mockup] Server: click — a list of servers to choose from; hover — server information.
  - SRSS announcement: name, interfaces, sessions, load, uptime.
  - DHCP — under discussion.
- [mockup] Remove the terminal number (it is in the title).
- [mockup] Resolution — also a menu (under discussion).
- [mockup] Drives — one icon.
  - Click — only the list of host drives: a checkmark at passed ones, a click passes or
    returns them.
  - Hover — information on each: label, serial number, model, capacity, whether it is passed.
- [mockup] Card — an icon; click — cards menu; hover — card information.

## Data sources

- **Servers.** Multicast SRSS announcement on `224.101.101.101:7009` every 20 s:
  - line `host= addr= time= numifs= flags= cpus= clock= period= starttime= load=`;
  - `interface=NAME ip=HEX mask=HEX bcast=HEX flags=`;
  - `sessions= idles=`, `#sig=`.
- **DTU DHCP** (class `SUNW.NewT.SUNW`): address, mask, gateway, MTU, lease. Option 43:
  - 0x21 — interface (`net1`);
  - 0x23 — server list;
  - 0x15 — AuthSrvr;
  - 0x16 — port 7009;
  - 0x18 — LogHost;
  - 0x19–0x1d — log levels.
- **Readers.** PC/SC on the host: pcscd, `libpcsclite.so.1`. Currently a Gemalto GemPC Twin is connected.
  Done (2026-10-24, `srpcsc.c`): readers and their cards in the "Cards" menu (type and number), "A card
  put into a reader: into the session" (on by default; `reader=manual`), radio "Pass an
  adapted card (by its number)" (default) / "Pass the card as is"
  (`reader_mode=asis`); changing the mode — the card is inserted again. Tooltip of the card icon — the mode.
  Debug channel: `readers`, `card reader N`. Details — `notes.md`, "Cards from host readers".
- **Card types of the server.** `/etc/opt/SUNWut/smartcard`: 38 Sun configs. The card vendor added
  `Acos3_16K.cfg` (ACS ACOS3: ATR history `410138…`, vendor tag in the ATR; SELECT `80a4000002ff00`, READ
  RECORD `80b20000` — 8 bytes of the number) and `eTokenPro_all.cfg` (eToken Pro 32K/64K/72K by ATR,
  GET DATA `00ca0181`).
  - Both are in `probe_order.conf`; MicroPayflex is not there, Payflex-All is.
  - "Rico/Rino" was not found in the available system images (5 images), neither by config names nor by
    contents.

## Resolution (experiments on the test server, 2026-10-22)

- The resolution is set when the terminal's Xsun starts: at the first connection of the terminal number (or
  card token) and after logging out of the session. It is taken from `startRes` in infoReq.
- Reconnecting with a different resolution changes neither an open session nor the login screen.
  - The session is drawn in the top-left corner, the rest of the field is black.
  - The session is locked at the same time (xscreensaver).
- A new terminal with `-g 1600x1200` immediately got a 1600×1200 login screen.
- Not checked: the login screen after logging out of the session — at the new resolution?

## Done after the mockup approval (2026-10-23)

- **Changing the screen resolution of this computer** (RandR): the emulator subscribes to `ConfigureNotify`
  of the root window and updates the Xlib screen size (like `XRRUpdateConfiguration`, without libXrandr):
  "The screen: …" in the menu — the new one; in full screen with "resolution of the screen" (and in kiosk at full screen)
  the session reconnects at the new resolution.
- **Resolution** is saved in `~/.config/srclient/srclient.conf` (`resolution=WxH`): selection in the menu,
  the `res` channel command. A temporary switch to full screen is not saved.
  - Priority: `-g`, then the saved one.
  - By default 1680×1050, if the window with title, menu and status bar fits entirely in
    `_NET_WORKAREA`; otherwise — the largest suitable one from the list. On the host the work area is 1920×1053,
    giving 1600×900.
- **Servers.** Announcements are received: subscription to the group on all IPv4 interfaces (with `INADDR_ANY` —
  only the default route interface, `term_test` is not heard). The server name is in the title.
- **Changing a card while one is inserted.** Removal at once, insertion of the new one — after 2 s. With an instant
  replacement the server dropped TCP 7009 while reading the new card.
- **TCP 7009 break.** Reconnect after 2 s, like a DTU; before, the client exited.
- **Window on the right workspace** — `SR_DESKTOP=N`: `_NET_WM_DESKTOP` before showing the window.
- **Session smaller than the window** — the card or terminal session was started earlier at a smaller resolution.
  - How it was: on the test server the root card session (`:5`) was started at 01:42 in 1024×768; when the card was inserted in the 1600×900 window,
    pieces of the previous screen remained on the right.
  - Now, on `connInf` (session connected), the screen is cleared to black, the session size is determined from
    the redraw area over 2.5 s.
  - If the session is smaller, the status bar shows "1600×900 · session 1024×768", a message appears,
    and the tooltip explains.
  - In the "Resolution" menu an item "As the session: W×H" appears. The debug channel command `state`
    reports `session=WxH`.
  - For the session to get the new resolution, it must be restarted on the server:
    `utsession -k -t TOKEN`. Verified 2026-10-23: a terminal session started at 1024×768 then
    got 1600×900. A session with a logged-in user is closed in the process.
- **A removed card came back into the list.** The list is re-read each time the "Cards" menu is opened,
  and the card from the `-C` option was added to it again. The launcher always passed `MicroPayflex.0000beef00000002`.
  - Now a card from `-c`/`-C` is added only if there is no list yet (first start).
  - The launcher does not set a card by default, only from `SR_CARD`.
- **Cards registered on the test server** (2026-10-23): root `…b1a8489fb36fc72b`,
  user1 `…442ef6d11f7b409e`, user2 `…88df91d346a583cf`. Login mode `optional`: with a card —
  "Welcome NAME" and a password.
- **srcopy on the server.** Installed into a directory under `/opt`; zones
  inherit `/opt`. Built on Solaris 10 (Sun C).

## Menu, tooltips, error codes (user, 2026-10-23)

- **Menu:** "Server" (was "DTU": servers, "Reconnect", "Exit"; "Connect" in English
  reads as a command, "Server" — as a section), "Keyboard", "Storage" (was "USB
  drives"), "Cards", "Display" (was "View": full screen, resolution), "?".
  At the bottom of "Storage" — "Pass newly plugged drives to the session" and "Prevent a server failure
  on a sudden drive removal (by faking the drive)" (names from 2026-10-29; off by default: a removed drive disappears at once, as from a DTU; on — srusb
  accepts writes until the server goes quiet and reports the loss; `srclient.conf` `unplug=answer|gone`).
  In "Storage" sections with headings, separated by a line: "USB drives of this computer" (flash drives, disks),
  "USB CD/DVD drives", "Folders of this computer".
- **Tooltips:** item name in the normal font, details (indented lines, and in the tooltip about a single
  item — everything after the heading) — smaller (Sans-8) and further right (x 22 instead of 10).
- **DTU error code** in the status bar — "Error NN D", if the state lasts 3 s: only what the
  emulator represents (connection and session): 22 — the server refuses the connection (port 7009 closed), 27 —
  the server does not answer (timeout, no route, unknown name), 24 — the server dropped the connection, 26 —
  connected, the session draws nothing, 6 — access denied (`access=denied`). Cable, DHCP, firmware — outside
  the emulator. Hover — explanation, click — the page with the needed code.
- **"?"** — "DTU error codes" (`tools/srss-client/doc/dtu-codes.ru.html` / `.en.html` — by the window language, in
  the browser via `xdg-open`; the directory — `SR_DOC_DIR` from the launcher, otherwise from the program path) and "About…".
  The page: all codes of table B-1 of the SRSS 4.0 manual, DHCP letters (B-2), for the emulator's codes — what
  to check on the server and on the client and how to fix it.
- **"Language / Язык"** (in the "?" menu, the label in both languages — found in any window language):
  "As in the settings of the environment" (default: `LC_ALL`, `LC_MESSAGES`, `LANG` — `ru*` Russian,
  otherwise English; on the right — which one results), "English", "Русский" (names — each in its own language).
  Switches immediately: menu and status lines, open menus, the window title; then messages and windows.
  The choice is saved in `srclient.conf` (`lang=en|ru`); "as in the environment" removes the line.

## RS-232 (user, 2026-10-29)
- A separate **"RS-232"** menu (between "Cards" and "Display"): what the terminal's serial port is connected to
  (on the server — `$UTDEVROOT/dev/term/a`; emulation — `srser.c` in srusb). One port, like a DTU — selection
  with a radio button:
  - "Off (nothing attached)" — default; a port enabled earlier remains on the server (a DTU
    always has it), data goes nowhere;
  - "Ports of this computer" — filled automatically when the menu opens: `/dev/ttyUSB*`, `/dev/ttyACM*`,
    `/dev/ttyAMA*` and `/dev/ttyS*` with a real UART (`/sys/class/tty/ttySN/type` is not 0); on the right — the name
    from `/dev/serial/by-id` (otherwise the driver);
  - "Added by hand" — a path (for example `/dev/pts/N` of a virtual machine's serial port;
    no such — "(no device)") or a pseudo-terminal for programs of this computer: `pty` (link
    `$XDG_RUNTIME_DIR/srserial`), `pty:LINK`; at the selected pseudo-terminal — its `/dev/pts/N` and the link;
    `tcp:HOST:PORT` — a TCP stream (a virtual machine's serial port), "(not connected)" while there is no connection.
- "Add a port…" — a dialog (default `pty`), the added one is selected at once; "Remove from the list" —
  a submenu of added ones (removing the selected one turns the port off).
- Switching — at once, without a restart (srusb command `serial SPEC`); the choice — in `srclient.conf`
  (`serial=SPEC|off`), added ones — `~/.config/srclient/serial.tsv`. Without a choice in the window, the launcher's
  `SR_SERIAL` applies.

## Terminal MAC, paste in dialogs, folder serial number (user, 2026-10-29)
- **MAC — its own for each network.** Without `-n` (`SR_SN`) the terminal SN is `08:00:20` and 3 bytes of FNV-1a from
  "`HOSTNAME NETWORK/PREFIX`": the network of this host's address through which the server is visible (interface mask).
  All servers of one terminal network see one MAC of the host, another network — a different one; after a restart the same
  one. Computed on each connection to the server (`sn_pick`, srclient.c); a server in another network —
  a new SN, srusb restarts with it. The MAC is no longer in the window title — it is in the status bar after
  the server: `ts-a (10.0.0.1) · pseudo-MAC 08:00:20:28:b2:44` (in the window — "pseudo-MAC": it never
  reaches the network, it is the terminal name in the SRSS protocol). A session without a card (`pseudo.SN`) — each SN has
  its own.
- **Paste in dialogs** (card name, server, folder, port): Ctrl+V (in any layout — by the key
  code V) and Shift+Insert — CLIPBOARD (empty — PRIMARY), middle button — PRIMARY. The first
  line is pasted, control characters are dropped, length — as when typing. Editing: Left/Right, Home/End,
  Backspace/Delete, a mouse click places the cursor; typing and pasting — at the cursor position, long text
  scrolls to the cursor.
- **Folder serial number** — from `HOSTNAME:/absolute/path` (used to be from the path): the same folder on
  another host is another flash drive. Server rules for the old folder serial numbers must be
  rewritten.

## Clearer menu item names (user, 2026-10-29)
- "Keyboard": "Layout of the session follows this computer" -> "Synchronize the keyboard layout";
  "Layout of the session is the other one (fix)" -> "Fix a layout synchronization failure".
- "Storage": "Pass inserted drives to the session" -> "Pass newly plugged drives to the session"
  (only those plugged in while the emulator is running: those present when srusb starts, including after
  changing the server, — by a click); "Pulled out while writing — the emulator answers for it" -> "Prevent a server
  failure on a sudden drive removal (by faking the drive)".
- "Display": "Full screen: the resolution of the screen" -> "Full screen: the resolution of the current monitor".
  With this checkmark in full screen the "Resolution" submenu is visible, but all items are grey (the resolution is the monitor's);
  in a window it works as before. The checkmark set in full screen immediately gives the monitor's resolution.
- Submenu "Resolution: W×H" -> "Window size: W×H" (the terminal screen size in the window), its item "Window size"
  -> "Fit the current window". In full screen the menu — Ctrl+Alt+Shift+M (the menu bar is hidden).
- "Cards": an inserted virtual card selected again is removed; "Remove the card" -> "Remove
  the inserted card (root)" (the card name, otherwise the token; "(reader ‹name›)"; no card — a grey "No card
  inserted"), separated by a line from "Create a virtual card", "Destroy a virtual card" (were "Create a card",
  "Delete the card"; confirmation and message — "Destroy", "destroyed").
- "Create a virtual card" (user, 2026-11-10): types — **Payflex** (the card Sun shipped
  for Sun Ray; the first one — default), MicroPayflex, acos3_16k (`CTYPES` in srui.c and srwin.c, emulation —
  EMU in srclient.c).

## Shortcuts (user, 2026-11-05)
- "Keyboard → Shortcuts…" — a window: a row for each significant menu item, by menu sections
  (Server: reconnect, another server, exit; Keyboard: paste the clipboard, get the clipboard,
  synchronize the layout, layout synchronization failure, the window itself; Storage: pass a folder, the two checkmarks;
  Cards: insert / remove the card; Display: full screen, monitor resolution, window size as the session /
  fit the window, **the whole menu at the pointer** — Ctrl+Alt+Shift+M; ?: DTU error codes).
- A click on a row (or Enter) — "press the keys…"; Esc — cancel, Backspace/Delete — no shortcut;
  arrows — through the rows. A shortcut needs Ctrl, Alt or Super (a key without them — for the session, refused
  with an explanation). A shortcut that already belonged to another item moves to the new one, the old one — no
  shortcut (stated in a line below the list). "Defaults" — all as they were: Ctrl+Alt+Shift+V, K, C,
  F, M, the rest without a shortcut.
- Effective and saved immediately: `srclient.conf` `key.ID=Ctrl+Alt+Shift+V` (`key.paste=` — no
  shortcut; no line — the default). In the menu, an item shows its shortcut. The shortcut keys are not
  passed to the session. In kiosk (`-K`) — only non-window ones: clipboard, layout, card. The build without a window
  (`-DNO_UI`) — the previous fixed shortcuts.

## Pseudo-MAC, status bar icons (user, 2026-11-05)
- **Pseudo-MAC by default — one for this computer** (FNV-1a from the host name). "Server → A pseudo-MAC of its own
  for each network" — the previous mode (from the host name and the network through which the server is visible);
  the choice — `srclient.conf` `pseudo_mac=network`, switching — immediately (reconnect, srusb with the new
  SN). With `-n` the item is grey ("set by -n"). Two windows on one host in the single mode — one SN: the second
  needs `-n`.
- "Server → Pass the pseudo-MAC to the session (080020…)" — by typing, like the clipboard paste; "… to the clipboard" —
  CLIPBOARD and PRIMARY. Form — 12 hex digits without colons, as in SRSS names (`IEEE802.…`, `pseudo.…`).
- **Icons — files `icons/*.xpm`** (XPM is C: included with `#include`, own parser, without libXpm,
  edited in GIMP); the state colour is a symbolic XPM colour (`s led`, `s body`), set at
  drawing. The window icon — `icons/srclient-16…32.xpm` from Tango (`mkicon.py`; transparency — 1 bit).
  `sricon.h` (hex) is gone.
- Status bar: on the left — **server** (tower; lamp: green — connected, orange —
  connecting, red — none); on the right — **RS-232** (DE-9 connector: 4 contacts on top, 5 below; grey —
  off, blue — port selected, orange — TCP not connected; tooltip — port and state, click —
  RS-232 menu), drives, card.
- **Dialogs and the shortcuts window are ordinary windows** (used to be on top of everything, grabbing keyboard and
  mouse: one could not switch to other programs): managed by the window manager (title,
  `WM_TRANSIENT_FOR` — above the emulator window, `_NET_WM_WINDOW_TYPE_DIALOG`, `_NET_WM_STATE_MODAL`),
  modal only for the emulator (its input is not accepted for now), closing with the cross — "Cancel".
  The keyboard is grabbed only while entering a shortcut in the shortcuts window (otherwise desktop
  shortcuts, Ctrl+Alt+…, do not reach the window). Verified with xfwm4: input into a dialog, switching to
  another program with the dialog open, Ctrl+Alt+D (an xfwm shortcut) set as a shortcut.
  Menus still grab (they close on a click outside).

## Translations (user, 2026-11-05)
- Window texts — gettext: English in the code (`_()`, `N_()`), translations — `tools/srss-client/po/LANG.po`
  (Russian — `ru.po`, 250 lines; template — `srclient.pot`; how to update — `po/README`).
  `srclient-launch.sh` builds `.mo` (msgfmt) into `build/srss-client/share/locale`. srclient reads
  `.mo` itself (without libintl: the language switches immediately, the build does not depend on the system).
- "? → Language / Язык": "As in the settings of the environment" (on the right — the locale language), English and all found
  catalogs (the name — `X-Native-Language` from the `.po` header); the choice — `srclient.conf lang=CODE`.
  Without `.mo` — English.

## Status bar — icons only (user, 2026-11-05)
- On the left, in a row, icons: **server**, **screen** (`icons/display.xpm`: a monitor with a window on the screen;
  the screen is blue — the session is at the window's resolution, orange — the session was started at another one), **drives** (the number of
  passed ones — next to it), **RS-232**, **card**. No captions: the server name and address, pseudo-MAC,
  window and session resolution, card name — in tooltips; click — a menu, as before.
- Then a vertical separator and text for all the remaining space: the DTU error code ("Error NN D",
  tooltip and click — as before), then messages.

## Building the window on Solaris 10 (2026-11-05)
- Two things got in the way, both — only in `srui.c`: `getifaddrs()` (not in Solaris 10, `<ifaddrs.h>` — since
  Solaris 11) — replaced with `SIOCGIFCONF` + `SIOCGIFFLAGS` (subscription to SRSS announcements on all
  interfaces); `Xutf8*` (not in X11R6.4 `/usr/openwin`, `X_HAVE_UTF8_STRING` is not defined) — without
  them `Xmb*` (the same in a UTF-8 locale).
- Builds with gcc 3.4.3 (`/usr/sfw/bin/gcc`) with Xft from `/usr/openwin` (the line — at the start of
  `srclient.c`); verified: connection to the server, login screen, menu, status bar. srusb —
  Linux only (usbfs): on Solaris there are no drives and no RS-232, the icons are grey. Sun C with the window was not
  tested.

## Microphone (user, 2026-11-05)
- As on a DTU (format — PROTOCOL.md, "Microphone"): while a program of the session records sound, utaudio every 2 s
  sends b2 (address and port of the receiver), the emulator answers c9 (the port of its sound socket) and sends packets
  ac + b1 of 240 samples each (5 ms, mono 48 kHz). b2 with 0xffff or 6 s without b2 — the end.
- Host sound — the `SR_MIC` command (writes s16 to stdout in host byte order, mono 48 kHz; by default
  `parec --raw --format=s16ne --rate=48000 --channels=1 --latency-msec=20` — PulseAudio/PipeWire,
  the default source), on Solaris — `/dev/audio`. The microphone is opened only while recording.
- "Server → The microphone of this computer to the session" (on by default; `srclient.conf` `mic=off`):
  off — the session gets silence (recording in the session continues, does not hang). No source (parec did not
  start, ended) — silence too.
- In the status bar, while the session records, a microphone icon (`icons/mic.xpm`): red — the sound of this
  computer, grey — silence; tooltip — from where and to where; click — the "Server" menu.
- Verified on Solaris 10 + SRSS 4.0: the source — a 440 Hz sine (`SR_MIC`), recording on the server 48 kHz —
  440 Hz, amplitude and waveform without distortion or gaps; microphone off — silence of the right length.

## Windows (user, 2026-11-05)
- The window — `srwin.c` (instead of `srui.c`, the same `srclient.c`: platform part — `srwin.h`, sockets — Winsock
  via `sk_*`), build — MinGW-w64 on Linux (`srclient-win.sh`): static `srclient.exe` and
  `srusb.exe` (Windows 7 and newer, x64) + `locale/` + `doc/`. Screen — DIB 32 bpp, menus — native, composition —
  as in the X11 window (Server, Keyboard, Storage, Cards, RS-232, Display, ?; section headings — small
  grey, drawn by the window), status bar — the same XPM icons with tooltips; keyboard — scan codes → HID,
  the session layout follows the Windows input language; sound — waveOut, microphone — waveIn; clipboard in
  both directions (from the session — `srcopy`); cards — `cards.tsv` and readers (`winscard.dll`); settings, logs
  — `%APPDATA%\srclient` (`srclient.conf`, `cards.tsv`, `folders.tsv`, `serial.tsv`, `srusb.log` — the same
  keys and formats as on Linux).
- Common with the X11 window is moved into files included by both windows: `srdrv.c` (drives and folders:
  list, srusb commands, `folders.tsv`), `srsv.c` (SRSS server announcements), `sri18n.c` (translations).
- **Server.** Server list — from SRSS announcements (224.101.101.101:7009, the group — on every enabled
  IPv4 interface), the current one is marked; the server name in the title and the icon tooltip — from the announcement. A server
  is visible once per each of its addresses in this computer's networks (as in X11).
- **Shortcuts** — the "Keyboard → Shortcuts…" window (as in X11): `srclient.conf`
  `key.ID=Ctrl+Alt+Shift+V`, a key — by position (HID code), not by layout; `Win+` instead of `Super+`
  (`Super+` from the Linux configuration is read). Shortcuts with Win that Windows takes for itself (Win+L,
  Win+D…) do not reach the window.
- **Drives and folders** — `srusb.exe` next to the program (`srusbw.c` instead of part of usbfs; the window
  starts it itself, the connection — TCP 127.0.0.1, `-C PORT`; `SR_USB=0` — without it, `SR_USB_PORT` — another
  port 7777). Folders — without administrator rights (`vdisk.c`; locks — named mutexes,
  overlay — `%LOCALAPPDATA%\srclient\cache`). Flash drives and USB CD/DVD drives (SetupAPI: a disk or drive with
  a USB parent; the system disk is not shown) are passed whole: volumes are locked and
  dismounted in Windows, the server's SCSI commands go to the device as is (SPTI). This needs
  administrator rights: "Storage → Drives: with administrator rights" (`usb_admin=1`) —
  srusb restarts via a UAC prompt, what was passed is passed again. `usb_verbose=1` — detailed
  `srusb.log` (every SCSI command).
- **RS-232** — also `srusb.exe` (`srser.c`, the platform part separate): `COM3` (server settings —
  in DCB, lines — EscapeCommFunction/GetCommModemStatus), `\\.\pipe\NAME` (a named pipe —
  a serial port of a Hyper-V virtual machine, VirtualBox "host pipe"; after a break — again
  in 3 s) or `tcp:HOST:PORT`; no pseudo-terminal. The COM port and pipe are read without blocking, srusb
  polls them every 20 ms. Ports in the menu — the Ports class of Device Manager (with names).
- **Windows firewall** (rules — as administrator, or "Allow" in the firewall prompt):
  - screen, sound and input go over UDP from server ports that the terminal does not know in advance; the firewall
    passes incoming UDP only from the address and port the program has already written to (verified) — without
    a rule the terminal hangs with code 26 (the window writes about this in the status bar and in the code tooltip):
    `netsh advfirewall firewall add rule name="srclient (Sun Ray)" dir=in action=allow
    program="PATH\srclient.exe" protocol=UDP profile=private`;
  - drives, folders and RS-232: the server (utstoraged, utseriald) connects to the terminal on TCP 7777:
    `netsh advfirewall firewall add rule name="srusb (Sun Ray drives)" dir=in action=allow
    program="PATH\srusb.exe" protocol=TCP localport=7777 profile=private`.
- Debug channel — `-D tcp:PORT` (127.0.0.1 only; `srctl.py -s tcp:PORT`, from another machine —
  via `ssh -L`); in Windows also `menu N[.K]` — items of menu N (its submenu K) as they will be when
  opened (text, `[*]` — checked, `[-]` — grey, `[>]` — submenu), and `usb COMMAND …` — an srusb command.
- Verified on Windows 10 22H2 (server — Solaris 10 + SRSS 4.0 in the same network): login screen, login,
  desktop, mouse, menus, typing digits, symbols and Cyrillic with session layout switching, sound;
  a folder and a flash drive in the session (writing in the session, reading in Windows); RS-232 via `tcp:` — 40 KB of all
  values 0–255 in both directions (checksum matched; on the server `stty raw -opost -iexten -ixon -echo`).
  Under Wine 10 — connection, screen, menus, status bar, shortcuts window, RS-232 `tcp:` with
  reconnection after a break. Physical COM adapters — not tested.
