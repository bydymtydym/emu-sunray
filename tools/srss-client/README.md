# Программный клиент Sun Ray (исследование)

Подробности протокола и ход работы — `docs/srss-client/notes.md`.

- `srclient.c` — клиент на C/Xlib (окно X, клавиатура, мышь, курсор, повтор потерянного, звук):
  - Debian: `cc -O2 -o srclient srclient.c $(pkg-config --cflags --libs xft) -lX11`
  - Solaris 10 (Sun Studio): `/opt/SUNWspro/bin/cc -O -DNO_UI -o srclient srclient.c
    -I/usr/openwin/include -L/usr/openwin/lib -R/usr/openwin/lib -lX11 -lsocket -lnsl` — без окна
    приложения (меню, строка состояния — `srui.c` только для Linux: ifaddrs, Xft); проверено
    2026-11-05: собирается, псевдо-MAC по сети выбирается (`terminal 080020… (ХОСТ 192.168.122.0/24)`)
  - запуск: `srclient [-g WxH] [-n SN] [-c ТИП.ID] СЕРВЕР` (SN — 12 hex, «MAC» терминала, у каждого
    клиента свой; `-c MicroPayflex.000031db0000010a` — вставленная смарт-карта; `-a ФАЙЛ` — звук:
    48 кГц, 16 бит, порядок байт машины; Linux: `-a /dev/stdout | aplay -f S16_LE -r 48000 -c 1`,
    Solaris: `-a /dev/audio`)
- `srclient-launch.sh` — запуск на хосте против тестового сервера (ярлык «Sun Ray» на рабочем столе):
  собирает клиент при изменении исходника, звук — в paplay, микрофон — из parec (пока сеанс пишет звук;
  другая команда — `SR_MIC`), журнал — `$XDG_RUNTIME_DIR/srclient.log`;
  в окне: Ctrl+Alt+Shift+C — карта, Ctrl+Alt+Shift+V — вставить буфер хоста (набором), Ctrl+Alt+Shift+K —
  поправить раскладку сеанса (она следует за раскладкой хоста), Ctrl+Alt+Shift+F — полный экран,
  Ctrl+Alt+Shift+M — меню (сочетания меняются: «Клавиатура → Горячие клавиши…»); нужен адрес в терминальной сети: `sudo ip addr add 192.168.14.250/20 dev term_test`
- `srclient-win.sh` — srclient для Windows (7 и новее, x64; окно `srwin.c` вместо `srui.c`): сборка
  MinGW-w64 на Linux (`apt install gcc-mingw-w64-x86-64 gettext`), `srclient-win.sh [КАТАЛОГ]` —
  `srclient.exe` (статический, без DLL), `locale/`, `doc/` (по умолчанию `build/srss-client-win`),
  каталог копируется как есть. Запуск: `srclient.exe [СЕРВЕР]` (нет — сервер из настроек или
  спросит); настройки, карты (`cards.tsv`) — `%APPDATA%\srclient`; ридеры — `winscard.dll`;
  накопители, каталоги и RS-232 — `srusb.exe` (флешки — с правами администратора, RS-232 — COM-порт,
  `\\.\pipe\ИМЯ`, `tcp:ХОСТ:ПОРТ`). Отладочный канал — `-D tcp:ПОРТ`
  (127.0.0.1; `srctl.py -s tcp:ПОРТ`). Подробно — `docs/srss-client/ui.md`, «Windows».
- `srusb.c` — проброс флешек и USB-приводов хоста в сеанс (TCP 7011/7777, как USB-порты DTU; Linux,
  usbfs; Windows — `srusbw.c`, SPTI, собирает `srclient-win.sh`): `cc -O2 -o srusb srusb.c`; `sudo srusb -n SN СЕРВЕР` — вставленные после запуска,
  `-a` — и уже вставленные, `-d VID:PID|СЕРИЙНЫЙ|3-2` — только эти, `-l` — список. Ярлык запускает его
  сам (`SR_USB=0` — без него).
  - `vdisk.c` (включается в srusb) — каталог хоста как флешка: `-f КАТАЛОГ`, в окне «Накопители →
    Передать каталог…»; изменения в сеансе возвращаются в каталог, изменения на хосте — флешка
    переподключается. Без сервера: `srusb -T КАТАЛОГ ОБРАЗ`, `srusb -S КАТАЛОГ ОБРАЗ`. Подробно —
    `docs/srss-client/notes.md`, «Каталог хоста как флешка».
- `srser.c` (включается в srusb) — последовательный порт терминала: `-s /dev/ttyUSB0` (порт хоста) или
  `-s pty` (псевдотерминал, ссылка `$XDG_RUNTIME_DIR/srserial`) или `-s tcp:ХОСТ:ПОРТ` (TCP-поток — например,
  последовательный порт виртуальной машины); на сервере — `$UTDEVROOT/dev/term/a`. Windows (srusb.exe):
  `COM3`, `\\.\pipe\ИМЯ` (порт виртуальной машины), `tcp:ХОСТ:ПОРТ`.
  В окне — меню «RS-232» (найденные порты, добавленные вручную, выключен), без окна — `SR_SERIAL=…`.
  Подробно — `docs/srss-client/notes.md`, «Последовательный порт», и `docs/srss-client/ui.md`, «RS-232».
- `sr_client.py`, `srproto.py` — прототип на Python (кадр в PPM, ввод по сценарию `SR_SCRIPT`).
- `srcopy.c` — копирование из сеанса в буфер хоста (через пиксели окна): `команда | srcopy`, `srcopy`
  (выделение), `srcopy -c` (CLIPBOARD); собирать на Solaris 10, ставить на сервер в каталог из PATH.
- `replay_server.py` — имитатор сервера: аутентификация на 127.0.0.1:7009 и потоки из записи
  (`replay_server.py ЗАПИСЬ ПОРТ[,ПОРТ] [СКОРОСТЬ] [С_СЕКУНДЫ]`, клиент — `srclient 127.0.0.1`);
  порты через `+` идут с одного адреса друг за другом — новый сервер на порту прежнего (`dtu-s6.pcap 41778+41058 6`: сеанс, затем экран входа).
- `probe_auth.py` — только аутентификация; `pcapdump.py`, `replay.py` — разбор записей tcpdump (`pcapdump.py ЗАПИСЬ usb` — сообщения USB 7777).
