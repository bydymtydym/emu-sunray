#!/usr/bin/env python3
# replay.py PCAP SRCPORT OUT.ppm [W H] — render server->DTU stream of one UDP flow offline
import sys
exec(open(__file__.replace("replay.py", "pcapdump.py")).read().split("def main")[0])
from srproto import Frame, parse
path, sport, out = sys.argv[1], int(sys.argv[2]), sys.argv[3]
W, H = (int(sys.argv[4]), int(sys.argv[5])) if len(sys.argv) > 5 else (1680, 1050)
fr = Frame(W, H); pend = b""; npk = 0; errs = 0; lastseq = None; lost = 0
for t, pr, s, sp, d, dp, data in packets(path):
    if pr != "udp" or sp != sport or len(data) < 16: continue
    seq = int.from_bytes(data[:2], "big")
    if lastseq is not None and seq != (lastseq + 1) & 0xffff: lost += 1; pend = b""
    lastseq = seq; npk += 1
    buf = pend + data[16:]
    used, pad, bad = parse(buf, fr)
    if bad is not None:
        errs += 1
        if errs <= 8: print("unknown op %02x at pkt %d off %d: %s" % (bad, npk, used, buf[used:used+24].hex()))
        pend = b""
    else:
        pend = buf[used:]
print("packets", npk, "seq gaps", lost, "unknown-op packets", errs)
print("stats", sorted((hex(k), v) for k, v in fr.stats.items()))
print("unknown", sorted((hex(k), v) for k, v in fr.unknown.items()))
fr.ppm(out)
