# Программный клиент Sun Ray (SRSS 4.0) — исследование

Цель: программа, работающая как DTU Sun Ray против SRSS 4.0 — в ВМ или на любой
машине. Целевая среда — Solaris 10 x86 (сборка — ВМ с Solaris 10: Sun Studio, заголовки X11),
прототипы — Debian 13 на хосте. Низкий приоритет (todo).

## Итог на 2026-10-22 02:00

**Прототип на Python работает**: `tools/srss-client/sr_client.py` проходит аутентификацию в utauthd
тестового сервера, получает экран Xsun, рисует его в кадр (PPM), шлёт клавиатуру и мышь — вход root/root,
диалоги TX, рабочий стол TX. Окна пока нет — кадр
пишется в файл; ввод — по сценарию `SR_SCRIPT`.

Запуск (хост, терминальная сеть тестового сервера на мосту term_test):
```sh
sudo ip addr add 192.168.14.250/20 dev term_test     # вне DHCP-диапазона SRSS (192.168.0.16+254)
cd tools/srss-client
SR_SCRIPT="6:click:500,430;7:type:root\n;9:type:root\n;16:click:510,652;24:click:330,654" \
  python3 sr_client.py 192.168.0.1 90 1024x768 /tmp/sr.ppm     # кадр каждые 5 с
```
`replay.py PCAP SRCPORT OUT.ppm [W H]` — отрисовать поток из записи; `pcapdump.py PCAP flows|tcp|udp`.

**Клиент на C/Xlib работает** (2026-10-22 02:10): `tools/srss-client/srclient.c` — окно X, живые
клавиатура (X keysym -> USB HID) и мышь, курсор с сервера (a9 -> XCreatePixmapCursor), повтор
потерянного. Собирается на Debian (`cc ... -lX11`) и на Solaris 10 (Sun C 5.7, без предупреждений);
бинарник для Solaris запущен на тестовом сервере (вывод — в Xvfb на хосте): вход, рабочий стол TX. Потери UDP:
поле заголовка сервера [2] = байты продолжения прошлой команды в начале пакета — после потери
разбор продолжается с первой целой команды, серверу уходит `c4 | 1 | первый iseq | последний iseq`
(очередь Damage Xsun) — он перерисовывает пропущенное (проверено). Опоздавшие пакеты отбрасываются.
Приёмный буфер UDP — до 8 МБ (Solaris: не больше udp_max_buf, 2 МБ).

Ввод проверен (поле имени: «Abc-123 xyz» — регистр, цифры, знаки). Карта: `-c ТИП.ID` -> infoReq
`type=ТИП id=ID` -> `connInf ... token=MicroPayflex.00001234deadbeef` (сервер принимает; с
зарегистрированной картой имя подставит сервер, как с настоящей). Вывод: при 32 bpp
0x00RRGGBB — прямая запись в XImage (иначе XPutPixel).

Проверка без экрана (хост): `Xvfb :77 -screen 0 1100x800x24 &; DISPLAY=:77 srclient 192.168.0.1`,
ввод — `xdotool`, снимок — `xwd -root | ffmpeg -f xwd_pipe -i - out.png`.

## Материалы (вне git — `build/srss-client/`)
- `srss40/` — файлы SRSS 4.0 с тестового сервера: `ddxSUNWsunray.so.1` (модуль Xsun, вывод на DTU; не stripped),
  `utauthd.jar` и модули, `utaudiod`, `libutmedia.so.1`, `utdevmgrd`.
- `dec/` — Java, декомпилировано CFR (`cfr.jar`): `utauthd/auth/utauthd/Terminal.java` — диалог с DTU.
- `dc/ddx/*.c` — модуль Xsun, декомпилирован Ghidra 12.1.4 headless (831 функция): `newtEnqueueEvents`
  (пакеты DTU->сервер), `newtMessageFlush` (сборка пакетов, LZ), `newtDatagramSend`, `lz_encode`,
  `dwt_encode`, `diffEncode`. Повторить: `ghidra_*/support/analyzeHeadless gproj ddx -import ФАЙЛ
  -scriptPath gscripts -postScript DecompFuncs.java ВЫХОД ALL` с `JAVA_HOME=build/srss-client/jdk-21*`.
- `cap/dtu-s1.pcap` — запись настоящего Sun Ray 3 (тестовый сервер, 2026-10-22 01:39–01:43): включение
  до окна входа; включение с картой, вход user1, рабочий стол, выход.
- `prot.ps`, `p.txt` — документ Paul Evans.
- Публичное: Kuhn <https://www.cl.cam.ac.uk/~mgk25/sunray/protocol.html>, Evans
  <http://www.leonerd.org.uk/sunray/prot.ps> (прошивка 1.x, 2003). Открытых реализаций нет.
- На сборочной ВМ Solaris 10 исходников Sun Ray нет (только X11 Solaris /devel/X).

## Протокол

### TCP 7009 (utauthd) — текст `КОМАНДА k=v ...\n`, без шифрования (Crypto.java не используется)
- DTU: `infoReq MTU=1500 _=1 barrierLevel=430 cause=insert ddcconfig=1:0 event=insert id=<sn>
  initState=1 pn=<UDP-порт> startRes=WxH:WxH state=disconnected tokenSeq=1 type=pseudo
  fw=<версия> hw=SunRayP9 namespace=IEEE802 sn=<MAC hex>`. Настоящий DTU ещё шлёт `clientRand`,
  `keyTypes`, `firstServer`, `realIP` (hex) — SRSS 4.0 их не требует. Обязательны `hw`, `sn`.
  Перед строками настоящий DTU шлёт 2/6 нулевых байт — сервер их пропускает.
- Сервер: `connInf useReal=true tokenSeq=1 module=StartSession.m1 access=allowed token=pseudo.<sn>`
  (с картой — `type=<карта> id=<номер>`, тогда module/token по карте).
- DTU: `connRsp _=1 access=allowed pn=<порт> state=connected tokenSeq=1 [dmXid=..] fw hw namespace sn`.
- Каждые ~20 с DTU: `keepAliveReq _=1 byteCount connTime idleTime latency lossCount pktCount pn state
  ...`, сервер: `keepAliveCnf`.
- TCP 7011 (utdevmgrd): `connect`, `beat t=..`, `device ...`/`unit ...` (USB-устройства DTU) —
  для экрана не нужен.

### UDP сервер -> DTU
Заголовок 16 байт: `seq | 0 | эхо раунда DTU | ? | ? | ? | 0x0100 | 0x0900 (0x0908 — LZ-режим)`.
Дальше команды, сплошным потоком через границы пакетов (неполная команда продолжается в следующем
пакете после его 16-байтного заголовка). Команда: `op u8 | flags u8 | iseq u16 | x | y | w | h u16`
+ данные:

| op | данные | смысл |
|---|---|---|
| a1 | 4 | ? (старт) |
| a2 | 4: цвет `xx RR GG BB` | заливка прямоугольника |
| a3 | 4 цвет + битмап | заливка по маске (1 — цвет, 0 — не трогать) |
| a4 | 4: sx, sy | копирование области |
| a5 | 4 цвет0 + 4 цвет1 + битмап | двухцветный битмап |
| a6 | строки по `rup(3*w,4)` байт, RGB | пиксели (строки выровнены на 4) |
| a8 | 8 | границы мыши |
| a9 | 8 (цвета) + 2 битмапа | курсор (форма, маска), x,y — горячая точка |
| ab | 4 | светодиоды клавиатуры |
| ac | 8 | ? |
| af | 12 (ff) | Pad — метка iseq, ждёт подтверждения |
| b9, d1, d8 | 0 | служебные (d1 — конец старта) |
| ad, bf, b3, b1 | ? | сжатые/прочие — не объявлять в c5 (b1 всё же пришёл 4–8 раз при входе) |

Битмап: строки по `rup(w,8)/8` байт, всё выровнено на 4.

### UDP DTU -> сервер
Заголовок 16 байт: `seq | 0 | раунд (растёт с каждым пакетом-сообщением) | 0x07d0 | полоса (bwGrant)
| 0x00ff | последний принятый seq сервера (подтверждение) | 0x0900` (бит 3 = 0x0908 — просить LZ
сжатие всего пакета: тело начинается «LZ»; прототип его не умеет — шлёт 0x0900).
Пустой пакет-подтверждение: заголовок + `0000`. Команды — 32-битное слово `тип<<24 | метка времени
24 бит (мс)` + данные:
- `c1` клавиатура: `0x0021 | модификаторы u16 | 6 кодов USB HID | 0000` (модификаторы: 1 Ctrl,
  2 LShift, 4 Alt, 8 LMeta, 0x20 RShift, 0x40 AltGr, 0x100 Num, 0x200 Caps);
- `c2` мышь: `0x40|кнопки (1,2,4) | x | y | 0`;
- `c5` возможности: по слову `op<<24 | параметр` на команду вывода (у Sun Ray 3: a6 1e40d5, a2 1cb001,
  bb, a5 25e00c, a3 27d00c, a4 27d003, ba, a7, ae, bc, b4, b5, ad, bf, 90, b3, b9 002040,
  aa 001001, d2 011fff). Прототип объявляет a6 a2 a5 a3 a4 aa b9 d2 — сервер рисует только ими;
- `c6` строка возможностей «com.sun.corona:P1:SunRayP9-<fw>» + двоичный хвост (взят с записи);
- `c7` три прямоугольника: максимум (0,0,0x1400,0x0640), текущий режим (0,0,W,H) ×2;
- `cb` статус (каждые ~0.1–0.5 с; взят с записи как есть), `c4` (? — 6 раз в записи).
Старт: пустой пакет, c6, c7+c1+c2, c5 (после первого пакета сервера).

## Дальше
1. ~~Окно и живой ввод~~ — srclient.c. Дальше: скорость вывода (XPutPixel по пикселю — медленно
   по сети; XShm/прямая запись в XImage), полноэкранный режим, размер окна = режим сервера.
2. Разобрать `b1` (приходит при входе, 4–8 пакетов, не объявлен — по newt*.c), `cb` (поля статуса),
   `c4` эпоха (сейчас 1), раскладка клавиатуры (сервер берёт по типу клавиатуры DTU — c6?).
3. Звук (utaudiod, libutmedia — отдельный UDP-поток), смарт-карта (infoReq с type/id карты), USB (7011)
   — позже; видео — позже.
4. Записи DTU: клавиатура/мышь (сеанс «abc ABC 123», Caps Lock), звук, видео — по мере надобности
   (пользователь готов сделать пару сеансов на аппаратном клиенте).
