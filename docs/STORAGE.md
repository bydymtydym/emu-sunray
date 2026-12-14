# Storage: flash drives, CD/DVD and host directories in a Sun Ray session

**English** | [Русский](STORAGE.ru.md)

The emulator (`tools/srss-client/srusb.c`, `vdisk.c`) attaches host USB storage devices and
host directories to an SRSS 4.0 session the same way a real DTU attaches them to its USB ports: the server sees
ordinary terminal devices and mounts them itself. Protocol (TCP 7011 and 7777) — `docs/PROTOCOL.md`; progress,
experiments and tests — `docs/srss-client/notes.md`.

## How it works

- **srusb** — a separate program alongside the window (the window starts it itself, `srusb -c`): it connects
  to the server on 7011 as the same terminal (same SN), announces DTU hubs and devices,
  listens on 7777 (the server connects there itself) and executes server requests.
- **Host flash drives and USB drives** (interface class 8, Bulk-Only): they are detached from the host driver
  (usb-storage) and work through usbfs (`USBDEVFS_CONTROL`, `USBDEVFS_BULK`; SET_CONFIGURATION,
  SET_INTERFACE, CLEAR_FEATURE — via their own ioctls), and are given back to the host on return or exit. The
  configuration descriptor is like a DTU's (full speed, bulk 64 bytes, no SuperSpeed descriptors). Drives mounted
  on the host are not used (unmount with `gio mount -u`; if busy — refusal listing the program names). Access to
  usbfs is via the udev rule `70-srusb.rules` (`uaccess` for storage devices).
- **Host directory** — a virtual flash drive: a FAT32 volume is built from the directory on the fly (like QEMU's vvfat),
  and the server's writes are transferred back to the directory (below).
- **What is passed through:** in the "Storage" menu — by checkbox; "Pass newly plugged drives to the session" —
  devices plugged in while the emulator is running. End of session (logout, card removal): the server
  unmounts the drive and closes the 7777 connection; srusb returns the device (the flash drive — to the host) with the
  message "pass it again" — just as with a DTU, the flash drive has to be inserted again.
- **After the emulator restarts**, directories that were in the session at logout or crash are passed
  again (`+/path` in `~/.config/srclient/folders.tsv`).
- **Removed during a write:** by default the drive disappears immediately, as with a DTU (the server writing to
  it may hang); "Prevent a server failure by faking the drive…" — srusb answers for the vanished
  drive until the server goes silent, and reports how much was not written.

## Directory as a flash drive (vdisk.c)

- USB 1d6b:0104, manufacturer `srclient`, model `Folder`, **serial number `SRDIR` + 15 hex** —
  FNV-1a 64 of `HOSTNAME:/absolute/path` (permanent; the same path on another host is a different
  flash drive; the window shows it in the folder list — a server rule can be written in advance).
- SCSI: INQUIRY (removable), READ CAPACITY(10/16), READ/WRITE(6/10), MODE SENSE, REQUEST SENSE.
  Disk — MBR, partition 0x0C starting at sector 2048, FAT32 (cluster 32 KiB up to 8 GiB, 64 beyond), volume = data +
  1 GiB, at least 2 GiB. Label — directory name (A-Z 0-9 _ -).
- Reading — directly from files; writing — to a layer (a sparse unnamed file in `~/.cache/srclient`).
  After 2 s without writes (or SYNCHRONIZE CACHE, return, exit) the volume is parsed and compared with the
  previous one: renames and moves, deletions, new and modified files (via a temporary file and
  rename, previous permissions, time from FAT — UTC) are transferred to the directory.
- Changes on the host will not be seen by the server itself (pcfs does not re-read FAT and directories): srusb "removes and
  inserts" the flash drive again (same serial number) when the directory has changed and the server has been silent for 5 s.
- Modified on both sides — the host file is left untouched, the session version is `NAME.from-session` next to it.
- One directory — one drive: the same one, one nested in or parent of an already passed one (and one passed by another
  emulator on the host) is not passed.
- Not included in the volume: directory symlinks, special files, files 4 GiB and larger, names invalid in FAT.

## What the server decides: mounting and permissions

The emulator only attaches the device; **whether to mount it and for whom is decided by the server**, as with a DTU.

**Stock SRSS 4.0 on Solaris 10.** There are no per-drive permissions: all or nothing.
- `utstoraged` services terminal storage devices, `utmountd` mounts the medium for the owner of the terminal
  session: `/tmp/SUNWut/mnt/USER/LABEL` and the `disk1`, `lastdrive` links next to it (on the
  login screen — for nobody; when the screen is locked — it mounts). Nothing needs to be allowed separately.
  Verified on Solaris 10 8/07 + SRSS 4.0 with an emulator directory (pcfs).
- To enable/disable immediately for the whole server: `/opt/SUNWut/sbin/utdevadm -e|-d -s usb` (services
  `usb`, `internal_serial`, `internal_smartcard_reader`; all enabled by default; `utdevadm` without
  options — status; the old `utusbadm` — the same).
- The drive serial number is visible in the device name: `/tmp/SUNWut/units/IEEE802.<SN>/devices/usb@1/
  hub@1/MANUFACTURER,MODEL,SERIAL@N,ctl` — the server can decide on its own from it.

**Permissions by serial number** — a server modification (this is how it is done on our test servers):
mounting goes through its own wrapper (the SRSS mount-preparation program
`/opt/SUNWut/lib/utprepmount`, called by `utmountd`, and the insert handler), which consults the table `SERIAL USER rw|ro|deny` (`*` — any;
the last matching line applies; no match — refusal) and mounts only
approved devices in the session zone. For emulator directories the serial is `SRDIR…` (see above), so a directory can be allowed
or denied like a flash drive. A drive inserted at the login screen is not mounted by such a handler at login
(it approves only insertion in an open session): after login — unplug and check the box.

## Speed and server patch (`tools/srss-server/storage-xfer.sh`)

Through the emulator, a drive is read and written at about 2 MB/s (DTU — 120–190 KB/s, USB 1.1).
The bottleneck is the server, not the terminal:
- utstoraged splits kernel I/O (up to maxphys, 56 KB) into SCSI commands the size of the LUN buffer =
  max(block size, 0x800), that is, **2 KB each** (`uts_get_media_params`, `uts_do_rw`);
- each command is three exchanges with the terminal (CBW, data, CSW), each waiting for a reply; the data itself already
  goes in 2 KB messages (the DTU limit, `ut_bulk_send`/`ut_bulk_receive`);
- srusb replies in 18 µs (median), the server takes 185–500 µs per reply: the emulator accounts for about 6% of the
  time.

**Patch:** buffer 0x800 → 0x10000 (the constant in `sub $0x800,%eax`; the location is found by the instruction pattern):
commands up to 56 KB, ~28 times fewer CBW/CSW exchanges, terminal messages — still 2 KB.

```sh
storage-xfer.sh status            # stock / patched / unknown version
storage-xfer.sh -r apply          # patch (original — utstoraged.before-xfer), restart the service
storage-xfer.sh -r revert         # restore the original
```
(The script is named without "utstoraged": `utstorage stop` does `pkill utstoraged` and would kill it. Restarting the
service disconnects drives in sessions.)

Verified on the test server (emulator, `dd` on the raw directory device, 16 MB): read 7.5 → 3.1 s,
write 8.4 → 3.5 s (2.1 → 5.2 and 1.9 → 4.7 MB/s), data reads back correctly. With a DTU (flash drive, CD/DVD) —
to be verified: fewer exchanges for it too, and the messages do not change.

## CD/DVD

USB drives are passed the same way (the medium is `cdrom`, mounted hsfs/udfs read-only); only **reading** is
declared. utstoraged services subclasses 06 (SCSI) and 05 (SFF-8070i); a drive with subclass 02
(ATAPI, many external ones) is not accepted by the stock server ("USB sub-class 0x2 not supported") — a patch to the
utstoraged subclass table is needed.

Disc writing is not declared by the emulator. Experiment on stock Solaris 10 + SRSS 4.0 (external DVD drive through the
emulator): USCSI commands reach the drive, but `cdrw` does not accept the Sun Ray device (it looks for a path under
`/devices/`, while they are in `/tmp/SUNWut/units/…`), `cdrecord` 2.01 does not write DVDs. In addition, SRSS
limits partition `p0` to a whole number of "cylinders" of an invented geometry (1 MiB up to 1 GiB, ~7.8 MiB
above): the server does not read the last sectors of the disc, files at the end of the disc give I/O error.
