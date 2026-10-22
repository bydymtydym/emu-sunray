#!/usr/bin/env python3
# pcapdump.py FILE [MODE] — Sun Ray traffic from a pcap (Ethernet/IPv4), no dependencies.
#   MODE tcp   — text lines of TCP 7009/7011 (utauthd, utdevmgrd)
#   MODE udp   — UDP datagrams: time, direction, length, first bytes (hex)
#   MODE flows — UDP/TCP flow summary
#   MODE usb   — USB over TCP 7777 (server <-> DTU, "UT" messages), decoded; [N] — at most N
import struct, sys, collections

def packets(path, seq=False):          # seq: TCP also yields the sequence number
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
        d = d[:14 + struct.unpack(">H", d[16:18])[0]]      # without Ethernet padding
        proto = d[23]
        src = ".".join(map(str, d[26:30])); dst = ".".join(map(str, d[30:34]))
        p = d[14 + ihl:]
        if proto == 17 and len(p) >= 8:
            sp, dp = struct.unpack(">HH", p[:4])
            yield t, "udp", src, sp, dst, dp, p[8:]
        elif proto == 6 and len(p) >= 20:
            sp, dp = struct.unpack(">HH", p[:4])
            off = (p[12] >> 4) * 4
            r = (t, "tcp", src, sp, dst, dp, p[off:])
            yield r + (struct.unpack(">I", p[4:8])[0],) if seq else r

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
    elif mode == "usb":
        usb(path, int(sys.argv[3]) if len(sys.argv) > 3 else 1 << 30)

# USB of a DTU (utstoraged connects to termip:7777 given in "device ... callme=dtu" on 7011).
# Message: "UT" | len u16 (whole message) | op u16 | ... (docs/srss-client/notes.md, "USB").
def streams(path):
    """TCP 7777 payload per direction, in order, retransmissions dropped: [(t, dir, bytes)]"""
    nxt = {}
    for r in packets(path, seq=True):
        if r[1] != "tcp": continue
        t, pr, s, sp, d, dp, data, sq = r
        if 7777 not in (sp, dp) or not data: continue
        k = (s, sp, d, dp)
        e = nxt.get(k, sq)
        if (sq - e) & 0x80000000:            # old data (retransmission): keep the new part
            data = data[(e - sq) & 0xffffffff:]
            if not data: continue
            sq = e
        nxt[k] = (sq + len(data)) & 0xffffffff
        yield t, ("S>D" if dp == 7777 else "D>S"), "%s:%d" % ((s, sp) if dp == 7777 else (d, dp)), data

def usb(path, n):
    buf = {}; t0 = None
    for t, dr, srv, data in streams(path):
        t0 = t0 or t
        k = (srv, dr); b = buf.get(k, b"") + data
        while len(b) >= 4 and b[:2] == b"UT" and len(b) >= struct.unpack(">H", b[2:4])[0]:
            ml = struct.unpack(">H", b[2:4])[0]; m = b[:ml]; b = b[ml:]
            print("%8.3f %s %s %s" % (t - t0, srv.split(":")[1], dr, m[4:24].hex(" ", 2)),
                  ("| " + m[24:56].hex() if ml > 24 else ""))
            n -= 1
            if n <= 0: return
        if b and b[:2] != b"UT":
            print("%8.3f %s %s ?? %s" % (t - t0, srv, dr, b[:32].hex())); b = b""
        buf[k] = b

if __name__ == "__main__":
    main()
