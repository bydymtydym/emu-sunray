# emu-sunray — программный терминал Sun Ray

Программа, работающая как терминал Sun Ray (DTU) против Sun Ray Server Software 4.0:
окно X11 (Linux; окно собирается и на Solaris 10 — без накопителей и RS-232) и Windows (MinGW-w64, без накопителей и RS-232), клавиатура и мышь, курсор, звук и видео, микрофон,
смарт-карты (виртуальные и из ридеров PC/SC), USB-накопители и каталоги хоста как флешки терминала,
буфер обмена в обе стороны.

## Состав

- `tools/srss-client/` — эмулятор (описание и сборка — `tools/srss-client/README.md`):
  - `srclient.c` (с `srui.c`, `srpcsc.c`) — клиент: протокол, окно, меню, строка состояния, карты;
  - `srusb.c` (с `vdisk.c`) — проброс USB-накопителей и каталогов хоста в сеанс;
  - `srcopy.c` — для сервера: копирование из сеанса в буфер хоста;
  - `icons/*.xpm` — значки окна и строки состояния (подключаются при сборке, `mkicon.py` — значок окна);
  - `srclient-launch.sh` — запуск на хосте (сборка, звук, srusb);
  - `srwin.c`, `srclient-win.sh` — окно и сборка для Windows (MinGW-w64);
  - `doc/dtu-codes.*.html` — коды ошибок DTU (открываются из меню «?»);
  - прототип и разбор записей на Python, `chaos.py`, `fsck-pair.sh`, `watch.sh` — тесты.
- `tools/srss-server/storage-xfer.sh` — для сервера SRSS 4.0: накопители терминалов в 2,4 раза быстрее
  (команды SCSI до 56 КБ вместо 2 КБ; правка utstoraged).
- `tools/pmatch.sh` — процессы хоста по командной строке; `tools/telnet.exp` — команды на сервере
  по telnet (для тестов).
- `docs/PROTOCOL.md` — протокол Sun Ray (SRSS 4.0) со стороны терминала; `docs/CLIPBOARD.md` — буфер
  обмена хост ⇄ сеанс (набор, srcopy); `docs/STORAGE.md` — накопители и каталоги, разрешения на
  сервере, скорость и правка utstoraged.
- `docs/srss-client/` — `state.md` (где остановились: готово, проверено, открыто), `notes.md`
  (протокол и ход работы), `ui.md` (окно), `test-plan.md` (план тестирования).

## Быстрый старт (Debian)

```sh
sudo apt install build-essential pkg-config libx11-dev libxft-dev pulseaudio-utils zenity
SR_SERVER=192.168.0.1 tools/srss-client/srclient-launch.sh
```

Нужен прямой маршрут в терминальную сеть сервера (адрес этой сети на хосте). Собранное —
в `build/` (не в git).
