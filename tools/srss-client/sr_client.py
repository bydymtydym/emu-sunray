#!/usr/bin/env python3
# sr_client.py SERVER [SECONDS] [WxH] [OUT.ppm] — software Sun Ray DTU prototype (SRSS 4.0):
# auth on TCP 7009, display on UDP; renders into a framebuffer, saves PPM periodically.
# Announces only simple drawing commands (c5 capabilities), see docs/srss-client/notes.md.
import socket, sys, time, select, struct
from srproto import Frame, parse, header, hid, kbd, mouse
import os

SERVER = sys.argv[1] if len(sys.argv) > 1 else "192.168.0.1"
SECS = float(sys.argv[2]) if len(sys.argv) > 2 else 30
W, H = map(int, (sys.argv[3] if len(sys.argv) > 3 else "1024x768").split("x"))
OUT = sys.argv[4] if len(sys.argv) > 4 else "/tmp/srclient.ppm"
SN = "080020fe0001"
HW = "SunRayP9"
FW = "4.3_146928-03_2011.10.10.14.05,Boot:MfgPkg_5.01_4.2_2010.03.16.12.44"
# capabilities: (opcode, 24-bit parameter) as sent by a real Sun Ray 3 (c5 records)
CAPS_ALL = [(0xa6, 0x1e40d5), (0xa2, 0x1cb001), (0xbb, 0x1e4003), (0xa5, 0x25e00c), (0xa3, 0x27d00c),
            (0xa4, 0x27d003), (0xba, 0x27d005), (0xa7, 0x2ce069), (0xae, 0x064001), (0xbc, 0x0e4003),
            (0xb4, 0x16400a), (0xb5, 0x16400a), (0xad, 0x2ce0e4), (0xbf, 0x2ce17d), (0x90, 0x000067),
            (0xb3, 0x000108), (0xb9, 0x002040), (0xaa, 0x001001), (0xd2, 0x011fff)]
SIMPLE = (0xa6, 0xa2, 0xa5, 0xa3, 0xa4, 0xaa, 0xb9, 0xd2)
CAPS = [c for c in CAPS_ALL if c[0] in SIMPLE]
C6 = bytes.fromhex("007839636f6d2e73756e2e636f726f6e613a50313a53756e52617950392d342e335f3134363932382d30335f"
                   "323031312e31302e31302e31342e30351b71d0ff0000003a0000000000000000000f002000060006000000"
                   "00000000040200001e000f000000800007002e0080000300010000000000000000")
CB = bytes.fromhex("0018008000060280ffffffffdcd600030003a24b")

T0 = time.time()
def ts():
    return int((time.time() - T0) * 1000) & 0xffffff
def word(t):
    return struct.pack(">I", t << 24 | ts())

u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.bind(("0.0.0.0", 0))
PN = u.getsockname()[1]
t = socket.create_connection((SERVER, 7009), timeout=5); t.setblocking(False)
def tsend(cmd, **kv):
    line = cmd + " " + " ".join("%s=%s" % kv_ for kv_ in kv.items()) + "\n"
    print("C> " + line.rstrip(), flush=True); t.sendall(line.encode())
ident = dict(fw=FW, hw=HW, namespace="IEEE802", sn=SN)
tsend("infoReq", MTU=1500, _=1, barrierLevel=430, cause="insert", ddcconfig="1:0", event="insert",
      id=SN, initState=1, pn=PN, startRes="%dx%d:%dx%d" % (W, H, W, H), state="disconnected",
      tokenSeq=1, type="pseudo", **ident)

fr = Frame(W, H)
srv = None; seq = 0; rnd = 2; ack = 0; pend = b""; started = False; npk = 0
last_cb = last_ka = last_save = time.time(); unk_logged = set()
def usend(payload=b"\0\0", newround=False):
    global seq, rnd
    seq += 1
    if newround: rnd += 1
    u.sendto(header(seq, rnd, ack) + payload, srv)

def startup():
    usend()
    usend(word(0xc6) + C6)
    rects = struct.pack(">4H", 0, 0, 0x1400, 0x0640) + struct.pack(">4H", 0, 0, W, H) * 2
    kbd = word(0xc1) + struct.pack(">HH", 0x21, 0) + b"\0" * 8
    mouse = word(0xc2) + struct.pack(">HHHH", 0x40, W // 2, H // 2, 0)
    usend(word(0xc7) + rects + kbd + mouse)
    usend(b"".join(word(0xc5) + struct.pack(">I", op << 24 | p) for op, p in CAPS), newround=True)
    print("startup sent; caps", [hex(c[0]) for c in CAPS], flush=True)

# SR_SCRIPT="8:type:root\n;11:type:root\n;20:click:512,384" — input after N seconds
actions = []
for a in filter(None, os.environ.get("SR_SCRIPT", "").split(";")):
    tm, kind, arg = a.split(":", 2); actions.append((float(tm), kind, arg.replace("\\n", "\n")))
def do_action(kind, arg):
    if kind == "type":
        for sh, c in hid(arg):
            usend(kbd(word(0xc1), sh, [c]), newround=True); time.sleep(0.03)
            usend(kbd(word(0xc1), 0, []), newround=True); time.sleep(0.03)
    elif kind in ("move", "click"):
        x, y = map(int, arg.split(","))
        usend(mouse(word(0xc2), 0, x, y), newround=True)
        if kind == "click":
            time.sleep(0.05); usend(mouse(word(0xc2), 1, x, y), newround=True)
            time.sleep(0.05); usend(mouse(word(0xc2), 0, x, y), newround=True)
    elif kind == "snap":
        fr.ppm(arg)
    print("action", kind, repr(arg), flush=True)
buf = b""; end = time.time() + SECS
while time.time() < end:
    r, _, _ = select.select([t, u], [], [], 0.1)
    if t in r:
        d = t.recv(65536)
        if not d: print("TCP closed"); break
        buf += d
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            s = line.decode(errors="replace").strip("\0")
            if not s: continue
            print("S> " + s, flush=True)
            if s.startswith("connInf"):
                tsend("connRsp", _=1, access="allowed", pn=PN, state="connected", tokenSeq=1, **ident)
    if u in r:
        d, a = u.recvfrom(65536)
        if srv is None:
            srv = a; print("display from", a, flush=True)
        npk += 1
        ack = struct.unpack(">H", d[:2])[0]
        if not started:
            startup(); started = True
        data = pend + d[16:]
        hist = []
        used, pad, bad = parse(data, fr, lambda *a: hist.append(a))
        if bad is not None:
            if True:
                print("unknown op %02x: %s; pkt seq %d len %d pend %d; prev %s" % (bad, data[used:used + 24].hex(), ack, len(d), len(data) - len(d) + 16, ["%02x i%d %d,%d %dx%d n%d" % h for h in hist[-3:]]), flush=True)
            pend = b""
        else:
            pend = data[used:]
        if pad is not None or npk % 8 == 0:
            usend()
    now = time.time()
    while srv and actions and now - T0 >= actions[0][0]:
        do_action(*actions.pop(0)[1:])
    if srv and now - last_cb > 0.5:
        usend(word(0xcb) + CB, newround=True); last_cb = now
    if now - last_ka > 20:
        tsend("keepAliveReq", _=1, state="connected", pn=PN, **ident); last_ka = now
    if now - last_save > 5:
        fr.ppm(OUT); last_save = now
fr.ppm(OUT)
print("packets", npk, "stats", sorted((hex(k), v) for k, v in fr.stats.items()),
      "unknown", sorted((hex(k), v) for k, v in fr.unknown.items()))
