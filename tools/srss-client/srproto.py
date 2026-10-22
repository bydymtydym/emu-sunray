# srproto.py — Sun Ray (SRSS 4.0) display protocol: parsing server->DTU commands, rendering into
# an RGB framebuffer, building DTU->server packets. Reverse engineered (docs/srss-client/notes.md).
import struct

def rup(n, a):
    return (n + a - 1) // a * a

def bmlen(w, h):
    return rup(rup(w, 8) // 8 * h, 4)

class Frame:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.fb = bytearray(w * h * 3)
        self.unknown = {}
        self.stats = {}

    def put(self, x, y, rgb):
        if 0 <= x < self.w and 0 <= y < self.h:
            i = (y * self.w + x) * 3
            self.fb[i:i + 3] = rgb

    def fill(self, x, y, w, h, rgb):
        x0, y0 = max(x, 0), max(y, 0)
        x1, y1 = min(x + w, self.w), min(y + h, self.h)
        if x1 <= x0: return
        row = rgb * (x1 - x0)
        for yy in range(y0, y1):
            i = (yy * self.w + x0) * 3
            self.fb[i:i + len(row)] = row

    def bitmap(self, x, y, w, h, bm, c1, c0=None):
        stride = rup(w, 8) // 8
        for r in range(h):
            for c in range(w):
                bit = bm[r * stride + c // 8] >> (7 - c % 8) & 1
                if bit: self.put(x + c, y + r, c1)
                elif c0 is not None: self.put(x + c, y + r, c0)

    def copy(self, sx, sy, x, y, w, h):
        rows = []
        for r in range(h):
            yy = sy + r
            if 0 <= yy < self.h:
                i = (yy * self.w + sx) * 3
                rows.append(bytes(self.fb[i:i + w * 3]))
            else:
                rows.append(None)
        for r, row in enumerate(rows):
            yy = y + r
            if row is None or not 0 <= yy < self.h: continue
            i = (yy * self.w + x) * 3
            self.fb[i:i + len(row)] = row[:max(0, (self.w - x) * 3)]

    def ppm(self, path):
        with open(path, "wb") as f:
            f.write(b"P6 %d %d 255\n" % (self.w, self.h))
            fb = bytearray(self.fb); fb[0::3], fb[2::3] = self.fb[2::3], self.fb[0::3]   # wire order B G R
            f.write(fb)

def rgb(c):  # 4 bytes: [flags] R G B
    return bytes(c[1:4])

def cmd_len(op, y, w, h, d):
    """length of command data after the 12-byte header, or None if unknown"""
    if op in (0xb9, 0xd1): return 0
    if op == 0xd8: return 8 * y
    if op == 0xa1: return 4 * w * h
    if op in (0xa2, 0xa4, 0xaa, 0xab): return 4
    if op in (0xa8, 0xac): return 8
    if op == 0xaf: return 12
    if op == 0xa3: return 4 + bmlen(w, h)
    if op == 0xa5: return 8 + bmlen(w, h)
    if op == 0xa9: return 8 + rup(rup(w, 8) // 8 * h * 2, 4)   # both bitmaps, padded together
    if op == 0xb1: return rup((w & 0xfff) * ((h >> 12) + 1) * 2, 4)   # sound
    if op == 0xa6: return rup(3 * w, 4) * h   # rows padded to 4 bytes
    if op == 0xad:
        if len(d) < 2: return -1
        return rup((struct.unpack(">H", d[:2])[0] & 0xfff) + 2, 4)
    return None

def parse(buf, frame, log=None):
    """parse commands in buf; returns (consumed, iseq_of_last_pad or None, error op or None)"""
    i, pad = 0, None
    while i + 12 <= len(buf):
        op, fl, iseq, x, y, w, h = struct.unpack(">BBHHHHH", buf[i:i + 12])
        d = buf[i + 12:]
        n = cmd_len(op, y, w, h, d)
        if n is None:
            frame.unknown[op] = frame.unknown.get(op, 0) + 1
            return i, pad, op
        if n < 0 or len(d) < n:
            return i, pad, None          # incomplete — continues in the next packet
        d = d[:n]
        frame.stats[op] = frame.stats.get(op, 0) + 1
        if op == 0xa2: frame.fill(x, y, w, h, rgb(d))
        elif op == 0xa3: frame.bitmap(x, y, w, h, d[4:], rgb(d))
        elif op == 0xa5: frame.bitmap(x, y, w, h, d[8:], rgb(d[4:8]), rgb(d[0:4]))
        elif op == 0xa4:
            sx, sy = struct.unpack(">HH", d[:4]); frame.copy(sx, sy, x, y, w, h)
        elif op == 0xa6:
            for r in range(h):
                j = r * rup(3 * w, 4)
                yy = y + r
                if 0 <= yy < frame.h and x < frame.w:
                    k = (yy * frame.w + x) * 3
                    m = min(w, frame.w - x) * 3
                    frame.fb[k:k + m] = d[j:j + m]
        elif op == 0xaf: pad = iseq
        if log: log(op, iseq, x, y, w, h, n)
        i += 12 + n
    return i, pad, None

# ---- DTU -> server ----
def header(seq, rnd, ack, bw=0x0404):   # bw: same value in both byte orders (see srclient.c)
    return struct.pack(">8H", seq & 0xffff, 0, rnd & 0xffff, 0x07d0, bw, 0x00ff, ack & 0xffff, 0x0900)

# USB HID keyboard usage codes for a text: list of (shift, code)
def hid(text):
    out = []
    for ch in text:
        sh = 0
        if "a" <= ch <= "z": c = 4 + ord(ch) - 97
        elif "A" <= ch <= "Z": c = 4 + ord(ch) - 65; sh = 2
        elif "1" <= ch <= "9": c = 0x1e + ord(ch) - 49
        elif ch == "0": c = 0x27
        elif ch == "\n": c = 0x28
        elif ch == " ": c = 0x2c
        elif ch == "-": c = 0x2d
        elif ch == ".": c = 0x37
        elif ch == "/": c = 0x38
        else: continue
        out.append((sh, c))
    return out

def kbd(word, shift, keys):
    k = bytes(keys[:6]) + bytes(6 - len(keys[:6]))
    return word + struct.pack(">HH", 0x21, shift) + k + b"\0\0"

def mouse(word, buttons, x, y):
    return word + struct.pack(">HHHH", 0x40 | buttons, x, y, 0)
