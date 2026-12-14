# Test plan for the software Sun Ray client (srclient, srusb, vdisk)

**English** | [Русский](test-plan.ru.md)

The goal is to find crashes, hangs and data loss under abrupt changes of the environment. At any
moment the user may:
- plug in or unplug a flash drive, card reader, or card;
- delete or rename a folder;
- change the layout, resolution, or server;
- log out of the session.

Stand: a freshly installed test server (2026-10-23), the host, the emulator on workspace 4. Test
terminal — Xvfb :99 (`SR_USB_PORT=7778`, its own serial number).

## 0. Preparation

1. **Sanitizer builds.**
   - `srclient-asan` and `srusb-asan`: `-fsanitize=address,undefined -g`.
   - `ASAN_OPTIONS=abort_on_error=1:log_path=…`, cores — `ulimit -c unlimited`.
   - Any sanitizer message is a failure, even if the program did not crash.
2. **Watcher** (`tools/srss-client/watch.sh`). Every second:
   - whether srclient and srusb are alive (pmatch);
   - whether the window answers `srctl state` within 2 s;
   - new log lines matching `ERROR|WARNING|lost|killed|signal|AddressSanitizer`.
   - Hang — no answer for 10 s: dump the stacks (`gdb -batch -p PID -ex "thread apply all bt"`).
3. **Integrity check** (`tools/srss-client/fsck-pair.sh DIRECTORY`).
   - Checksums of all files in the host folder and on the server's `/rmdisk/USER/LABEL` (telnet).
   - Only when idle: the icon is not blinking, `act idle` for more than 10 s.
4. **Collect from the server after each test:**
   - the storage service log on the server (new lines);
   - `mount | grep rmdisk`;
   - whether `utstoraged` and `utmountd` are alive, whether there are new `core` files in `/var/core`;
   - `utsession -p`.
5. **Server.**
   - `usb-storage.tsv` rules: test folders and flash drives — root and user1 rw, one flash drive — ro,
     one — deny.
   - Cards: root, user1, user2 — registered on the server.
   - Passwords: root — known; for user1 and user2 sessions a user logs in, and screen lock with layout is tested there too.
6. **Test folders** (`build/srss-client/t/`), each with its own serial number:
   - `small` — 50 files, Cyrillic, nesting;
   - `big` — a 3.9 GB file;
   - `many` — 20,000 files;
   - `odd` — names FAT cannot hold, non-UTF-8, symlinks, a symlink loop, hard links, a sparse
     file, a file without read permission;
   - `nest` and `nest/inner` — both are passed.

Who acts: **[I]** — by script via srctl/telnet; **[U]** — the user by hand (physical
devices), while I collect logs and give the next command.

## 1. Startup, network, server

| No. | Action | Expected |
|---|---|---|
| 1.1 | [I] Start without a server, with a wrong address, with an address without SRSS | Window alive, "no connection", retry every 3 s; menus work |
| 1.2 | [I] On the server, `ifconfig` the terminal interface down for 30 s, then for 5 min | Reconnect without restarting; drives — as in item 4.9 |
| 1.3 | [I] `utrestart` on the server with a flash drive and folder passed | Client reconnects; drives returned with a message, folder data intact |
| 1.4 | [I] Server reboot while writing to the folder | Data written before the reboot is in the folder; client waits for the server |
| 1.5 | [I] Change the server in the menu while a folder is passed and being written to | srusb restarts; changes applied before leaving; no duplicate srusb |
| 1.6 | [I] Two clients with the same SN; two with different SNs and the same srusb port | Clear error, no crash of the second one |
| 1.7 | [I] `kill -STOP` the client for 60 s, then `-CONT` | Server drops the connection, client reconnects |
| 1.8 | [I] `kill -9 srusb`, `kill -9 zenity` while choosing a folder | Window alive, passthrough off with a message (or srusb restarts); the dialog can be opened again |
| 1.9 | [I] Corrupted `cards.tsv`, `folders.tsv`, `srclient.conf`: garbage, long lines, no permissions | Bad lines skipped, no crash |
| 1.10 | [U] Close the window while the icon is blinking orange | Server changes applied before exit (or explicitly said that they were not) |

## 2. Cards

| No. | Action | Expected |
|---|---|---|
| 2.1 | [I] `card in/out` 50 times in a row with 0–300 ms intervals, with random cards | No crash; at the end — the session of the last card, screen intact |
| 2.2 | [I] Change the card while typing a password and during login | No crash, server does not drop 7009 permanently |
| 2.3 | [I] Delete the current card from the list; a card with an unregistered token | Card removed; "no access" from the server, no crash |
| 2.4 | [I] Insert a card during a 7009 reconnect and during a resolution change | Card applied after connecting |
| 2.5 | [U] Connect and disconnect the card reader on the host (both), insert and remove a card in the reader, during operation and while changing the card in the emulator | No crash (readers in the emulator do not work yet — only stability is checked) |
| 2.6 | [I] Card removed while a folder is passed and being written to | Drive returned (item 4.9), writes before removal are in the folder |

## 3. Host flash drives (real) — [U] by hand, [I] watching

| No. | Action | Expected |
|---|---|---|
| 3.1 | Insert with "pass inserted drives" on and off | Passed, or listed without a checkmark |
| 3.2 | Remove: while idle; during mounting; during copying on the server in both directions | No srusb crash; server unmounts; logged |
| 3.3 | Pass or return by clicking 20 times quickly | Menu state matches the server |
| 3.4 | Flash drive mounted on the host (automount), pass it | Unmounted by udisks or refused with a message |
| 3.5 | Two flash drives at once; remove one while working with the other | The second one is unaffected |
| 3.6 | Flash drive without partitions, unformatted, with ro rule, with deny rule | Server behavior; srusb does not crash |
| 3.7 | Remove and immediately insert the same flash drive (within 1 s) | No "ghost" in the list, remounted |
| 3.8 | CD drive: open and close the tray, remove the drive with a disc | No crash |

## 4. Folders (vdisk)

| No. | Action | Expected |
|---|---|---|
| 4.1 | [I] Pass and return 20 times in a row, including during mounting | No crash, no stuck mounts on the server |
| 4.2 | [I] Delete the folder on the host: while idle; during server writes; during reconnect | Drive returned "no folder"; greyed out in the list; srusb alive |
| 4.3 | [I] Rename or move the folder, replace it with a file, then restore it | As 4.2; after restoring — available again |
| 4.4 | [I] chmod 000 a subfolder or file, a file disappears between enumeration and reading | Read returns zeros or a SCSI error, no crash; server does not hang |
| 4.5 | [I] A file grows while the server reads it (a log is being appended) | Reconnect after quiescence; content consistent |
| 4.6 | [I] `big` (3.9 GB), `many` (20,000), `odd` | Volume built in reasonable time; skipped entries logged; mounted |
| 4.7 | [I] Server fills the volume (1 GiB free), writes beyond the free space | ENOSPC on the server, host intact |
| 4.8 | [I] Host: out of space in `~/.cache` (write overlay) | SCSI write error, message; no crash and no loss of already transferred data |
| 4.9 | [I] Logout or card removal while writing | What arrived is transferred; drive returned |
| 4.10 | [I] One file changed simultaneously on the host and on the server within 5 s | Predictable result (server write, then reconnect); other files not corrupted |
| 4.11 | [I] `nest` and `nest/inner` both passed, writing to both | Risk of double transfer — record the behavior, decide (forbid nested?) |
| 4.12 | [I] One folder in two emulators (different SNs) | Record; probably a prohibition is needed (locking by path) |
| 4.13 | [I] `kill -9 srusb` with untransferred writes | Documented loss (the overlay is an unnamed file); after restart — consistent |
| 4.14 | [I] Names: rename on the server to a name the host will not accept; case (README.TXT and readme.txt) | No crash, predictable |
| 4.15 | [I] A folder on a host flash drive that is then removed | As 4.2 |

## 5. Keyboard, clipboard, lock

| No. | Action | Expected |
|---|---|---|
| 5.1 | [I] Host layout switched 50 times in 5 s, while typing | Session and host match after quiescence (or Ctrl+Alt+Shift+K) |
| 5.2 | [U] Lock in ru, unlock, change layout on the locked screen | Password typed in Latin works; afterwards — the previous layout |
| 5.3 | [I] Paste a 100 KB clipboard, paste while changing the card, paste again before the first finishes | No crash, the queue loses no characters (or is clearly cancelled) |
| 5.4 | [I] srcopy in the session: 1 MB, binary data, during redraw | No crash |

## 6. Screen, window

| No. | Action | Expected |
|---|---|---|
| 6.1 | [I] Resolution cycled 20 times, during USB transfers and card changes | No crash; session size is detected |
| 6.2 | [I] Full screen on/off 20 times, move the window between workspaces | No leaks or crashes |
| 6.3 | [U] Change the host monitor resolution, second monitor | Window stays usable |
| 6.4 | [I] Menus and dialogs are open when an event arrives (card, flash drive, folder disappeared) | Menu rebuilt without a crash |
| 6.5 | [I] Tooltip is open, a device is removed | No access to a deleted element (ASan) |

## 7. Long chaos run

`tools/srss-client/chaos.py` — 2 hours of random actions from sections 1, 2, 4, 5, 6 with weights and
random pauses of 0–5 s. Every 5 minutes — quiescence and an integrity check (item 0.3). A separate
30-minute run — with user participation: the script writes to chat "now unplug the flash drive / insert
a card into the reader".

## 8. Criteria

- srclient and srusb do not crash; ASan and UBSan are silent; no hangs longer than 10 s.
- Drive state in the window matches the server (checkmark = mounted) within 5 s.
- Folder data: everything the server wrote and closed ends up on the host. Losses — only
  in documented cases (4.13).
- The server is healthy after the test: no stuck mounts in `/rmdisk`, utstoraged alive, no core files.
- Findings go to the to-do list and are fixed, followed by a rerun of the test.
