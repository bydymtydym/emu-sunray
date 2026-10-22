#!/usr/bin/env python3
# pcapdump.py FILE [MODE] — Sun Ray traffic from a pcap (Ethernet/IPv4), no dependencies.
#   MODE tcp   — text lines of TCP 7009/7011 (utauthd, utdevmgrd)
#   MODE udp   — UDP datagrams: time, direction, length, first bytes (hex)
#   MODE flows — UDP/TCP flow summary
import struct, sys, collections

def packets(path):
    f = open(path, "rb")
    gh = f.read(24)
    endian = "<" if gh[:4] in (b"\xd4\xc3\xb2\xa1", b"\x4d\x3c\xb2\xa1") else ">"
    nano = gh[:4] in (b"\x4d\x3c\xb2\xa1", b"\xa1\xb2\x3c\x4d")
    while True:
        h = f.read(16)
        if len(h) < 16:
            return
        s, us, il, ol = struct.unpack(endian + "IIII", h)
        d = f.read(il)
        t = s + us / (1e9 if nano else 1e6)
        if len(d) < 34 or d[12:14] != b"\x08\x00":
            continue
        ihl = (d[14] & 15) * 4
        proto = d[23]
        src = ".".join(map(str, d[26:30])); dst = ".".join(map(str, d[30:34]))
        p = d[14 + ihl:]
        if proto == 17 and len(p) >= 8:
            sp, dp = struct.unpack(">HH", p[:4])
            yield t, "udp", src, sp, dst, dp, p[8:]
        elif proto == 6 and len(p) >= 20:
            sp, dp = struct.unpack(">HH", p[:4])
            off = (p[12] >> 4) * 4
            yield t, "tcp", src, sp, dst, dp, p[off:]

def main():
    path = sys.argv[1]; mode = sys.argv[2] if len(sys.argv) > 2 else "flows"
    t0 = None
    if mode == "flows":
        c = collections.Counter(); b = collections.Counter()
        for t, pr, s, sp, d, dp, data in packets(path):
            k = "%s %s:%d > %s:%d" % (pr, s, sp, d, dp); c[k] += 1; b[k] += len(data)
        for k, n in c.most_common(40):
            print("%6d pkts %9d bytes  %s" % (n, b[k], k))
    elif mode == "tcp":
        for t, pr, s, sp, d, dp, data in packets(path):
            if pr != "tcp" or not data: continue
            t0 = t0 or t
            for line in data.decode(errors="replace").splitlines():
                print("%8.3f %s:%d>%s:%d %s" % (t - t0, s, sp, d, dp, line))
    elif mode == "udp":
        n = int(sys.argv[3]) if len(sys.argv) > 3 else 100
        for t, pr, s, sp, d, dp, data in packets(path):
            if pr != "udp" or sp in (67, 68) or dp in (67, 68): continue
            t0 = t0 or t
            print("%8.3f %s:%d>%s:%d %4d %s" % (t - t0, s, sp, d, dp, len(data), data[:48].hex()))
            n -= 1
            if n <= 0: break

if __name__ == "__main__":
    main()
