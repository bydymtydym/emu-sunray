# Clipboard between the host and a Sun Ray session

**English** | [Русский](CLIPBOARD.ru.md)

The Sun Ray protocol (SRSS 4.0) has no clipboard: the terminal is a screen, keyboard, and mouse; everything
else lives on the server. The emulator (`tools/srss-client`) moves text in both directions using what the
protocol does have: **to the server — by typing on the keyboard, from the server — via screen pixels**. The server requires nothing
extra except the small `srcopy` program for the reverse direction.

## Host → session: typing (Ctrl+Alt+Shift+V)

“Keyboard → Pass the clipboard to the session” (default shortcut Ctrl+Alt+Shift+V,
changeable in “Shortcuts…”):

1. The window takes the text from the host CLIPBOARD (if empty — PRIMARY) — after the shortcut keys are released
   (otherwise Ctrl/Alt/Shift would end up in the typed text).
2. Each character is translated into a USB HID key press with or without Shift (`paste_text`, srclient.c):
   Latin letters and ASCII characters — using the US layout, Cyrillic — using ЙЦУКЕН. If another layout is needed,
   a session layout switch is queued (Alt+Shift — just as the user switches it;
   the emulator tracks which layout the session currently has). Characters that are the same in both layouts
   (digits, space, `-=!%*()_+`, newline, tab) do not switch the layout.
3. The queue is sent to the server one key press every 4 ms (messages `c1`, as on a DTU). `\r\n` — one line
   break; characters that are in neither layout are skipped.
4. In the status bar — “Inserting N characters (Esc — stop)”. It is stopped by: any key (it
   itself is not sent), card insertion/removal, another session, connection loss — with the number of untyped characters.

Works in any field of any session program and on the login screen (it is ordinary typing). Limitations:
speed (about 125 characters per second: key press and release — 4 ms each), autocorrect and auto-indent in editors trigger as with manual typing,
characters outside US/ЙЦУКЕН are not transmitted.

**Pseudo-MAC into the session** (“Server → Pass the pseudo-MAC to the session”) — the same mechanism: it types
`080020xxxxxx`.

## Session → host: srcopy (an image with text)

`srcopy` — a program for the server (`tools/srss-client/srcopy.c`, Solaris 10 and Linux, Xlib only):

```sh
command | srcopy          # text from stdin
srcopy                    # the session's selection (PRIMARY)
srcopy -c                 # the session's clipboard (CLIPBOARD)
```

For 2 s it shows a small window in the upper-left corner of the screen whose pixels are the text itself:
3 bytes per pixel (R, G, B), 128 pixels per line; at the beginning — the marker `SRC` `LIP`, the length (24 bits)
and the byte sum (24 bits). The server sends the pixels to the terminal losslessly (command a6, B G R), the emulator
recognizes the marker at the start of the rectangle (`pixels`, srclient.c), waits until the whole window is drawn and
the sum matches, and makes the text the owner of the host CLIPBOARD and PRIMARY (`clip_take`, `clip_request`:
UTF8_STRING, STRING, TEXT). A real DTU will show a colored stripe for 2 s — no harm done.

Limits: as much as fits on the screen (1280×900 — about 315 KB; more — refusal with the limit);
does not work on a locked screen (the lock window is on top); does not change the encoding (the session's UTF-8
comes through as is). Verified: 1 MB — refusal with a message, 123 bytes with Cyrillic — intact.

Building on Solaris 10 (Sun Studio):
```sh
cc -O -o srcopy srcopy.c -I/usr/openwin/include -L/usr/openwin/lib -R/usr/openwin/lib -lX11
```
Install into a directory that is in the PATH of all server users; “Keyboard → Get
the clipboard of the session…” in the emulator window reminds you how to use it.

## Host clipboard in the emulator window

- **Dialogs** (card name, server, directory, port): Ctrl+V in any layout (by key code V) and
  Shift+Insert — CLIPBOARD (if empty — PRIMARY), middle button — PRIMARY; the first line is pasted,
  control characters are discarded; editing — Left/Right, Home/End, Backspace/Delete, a click places
  the cursor.
- **New virtual card token** after “Create a virtual card” — immediately into CLIPBOARD and PRIMARY
  (to register it on the server).
- **Pseudo-MAC** — “Server → Pass the pseudo-MAC to the clipboard” (`080020xxxxxx`, as in SRSS names
  `IEEE802.…`, `pseudo.…`).

## Why this way

- A separate channel (a TCP service on the server) would require a new server service and access to the user's X session;
  typing and pixels go along the same paths as on a real terminal, work with any
  SRSS 4.0 server, and open nothing new on the network.
- To the server — typing, not X-selection pasting: the server has no “owner” of the host text, while typing
  is understood by any program, including the login window and console programs.
