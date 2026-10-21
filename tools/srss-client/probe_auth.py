#!/usr/bin/env python3
# probe_auth.py SERVER [SECONDS] — handshake with utauthd (TCP 7009) as a pseudo Sun Ray DTU;
# logs every TCP line and the first UDP datagrams (hex) to stdout.
import socket, sys, time, select

SERVER = sys.argv[1] if len(sys.argv) > 1 else "192.168.0.1"
SECS = float(sys.argv[2]) if len(sys.argv) > 2 else 20
SN = "080020fe0001"            # fake MAC (Sun OUI)
FW = "4.0_48,REV=2007.12.10.16.40"

u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
u.bind(("0.0.0.0", 0))
PN = u.getsockname()[1]

t = socket.create_connection((SERVER, 7009), timeout=5)
t.setblocking(False)

def send(cmd, **kv):
    line = cmd + " " + " ".join("%s=%s" % (k, v) for k, v in kv.items()) + "\n"
    print("C> " + line.rstrip(), flush=True)
    t.sendall(line.encode())

base = dict(_="1", hw="SunRayS1", fw=FW, id=SN, sn=SN, type="pseudo", event="insert",
            cause="insert", tokenSeq="1", pn=PN, state="disconnected", initState="1",
            startRes="1024x768", MTU="1500", barrierLevel="0")
send("infoReq", **base)

buf = b""
n_udp = 0
end = time.time() + SECS
while time.time() < end:
    r, _, _ = select.select([t, u], [], [], 0.5)
    if t in r:
        d = t.recv(65536)
        if not d:
            print("TCP closed"); break
        buf += d
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            s = line.decode(errors="replace")
            print("S> " + s, flush=True)
            cmd = s.split(" ", 1)[0]
            if cmd == "connInf":
                send("connRsp", _="1", access="allowed", tokenSeq="1", pn=PN, state="connected",
                     hw=base["hw"], sn=SN, id=SN, type="pseudo")
            elif cmd == "keepAliveInf":
                send("keepAliveRsp", hw=base["hw"], sn=SN)
            elif cmd == "discInf":
                pass
    if u in r:
        d, a = u.recvfrom(65536)
        n_udp += 1
        if n_udp <= 40:
            print("U< %s:%d len=%d %s" % (a[0], a[1], len(d), d[:64].hex()), flush=True)
print("udp packets:", n_udp)
