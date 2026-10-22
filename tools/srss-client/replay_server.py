#!/usr/bin/env python3
# replay_server.py PCAP PORT[,PORT...] [SPEED] [START_S] — fake SRSS server for testing srclient
# without a terminal server: answers the auth (TCP 7009 on 127.0.0.1), then replays the recorded
# server->DTU UDP flows from the given server ports (each from its own local socket, so the client
# sees separate connections) with the recorded timing (SPEED>1 — faster), from START_S seconds.
#   python3 replay_server.py cap/dtu-s5.pcap 40652,41734 1 210 &
#   DISPLAY=:80 srclient -g 1680x1050 -a /tmp/a.raw 127.0.0.1
import socket, sys, time, re
from pcapdump import packets

pcap, ports = sys.argv[1], [int(p) for p in sys.argv[2].split(",")]
speed = float(sys.argv[3]) if len(sys.argv) > 3 else 1.0
start = float(sys.argv[4]) if len(sys.argv) > 4 else 0.0

ls = socket.socket(); ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
ls.bind(("127.0.0.1", 7009)); ls.listen(1)
print("waiting for the client on 127.0.0.1:7009", flush=True)
c, _ = ls.accept()
buf = b""
while b"\n" not in buf:
    buf += c.recv(4096)
line = buf.decode(errors="replace").strip("\0\n")
pn = int(re.search(r"\bpn=(\d+)", line).group(1))
c.sendall(b"connInf useReal=true tokenSeq=1 module=StartSession.m1 access=allowed token=pseudo.replay\n")
print("client UDP port", pn, flush=True)

socks = {}
for p in ports:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("127.0.0.1", 0)); socks[p] = s
t0 = w0 = None; n = 0
for t, pr, src, sp, dst, dp, data in packets(pcap):
    if pr != "udp" or sp not in socks:
        continue
    if t0 is None:
        t0 = t
    if t - t0 < start:
        continue
    if w0 is None:
        w0 = time.time() - (t - t0 - start) / speed
    delay = w0 + (t - t0 - start) / speed - time.time()
    if delay > 0:
        time.sleep(delay)
    socks[sp].sendto(data, ("127.0.0.1", pn)); n += 1
print("replayed", n, "packets", flush=True)
time.sleep(2)
