#!/usr/bin/env python3
# mkicon.py — the window icon of srclient (_NET_WM_ICON) -> icons/srclient-N.xpm: "computer" of the
# Tango icon theme (CC0-1.0; the icon of the desktop launcher), sizes 16, 22, 24, 32. XPM: 2
# characters per pixel, transparent below alpha 128 (XPM has no partial alpha). srui.c includes them.
from PIL import Image
import string
D = "/usr/share/icons/Tango/%dx%d/devices/computer.png"
CH = string.ascii_letters + string.digits + "+-*/=@#$%&!?.,:;<>()[]{}^~_|"
for s in (16, 22, 24, 32):
    im = Image.open(D % (s, s)).convert("RGBA")
    px = list(im.getdata())
    cols = sorted({(r, g, b) for r, g, b, a in px if a >= 128})
    code = {c: CH[i // len(CH)] + CH[i % len(CH)] for i, c in enumerate(cols)}
    rows = []
    for y in range(s):
        rows.append("".join(code[px[y * s + x][:3]] if px[y * s + x][3] >= 128 else "  " for x in range(s)))
    out = ["/* XPM */", "/* srclient window icon %dx%d: Tango \"computer\" (CC0-1.0), mkicon.py */" % (s, s),
           "static char *srclient_%d[] = {" % s, '"%d %d %d 2",' % (s, s, len(cols) + 1), '"   c None",']
    out += ['"%s c #%02X%02X%02X",' % (code[c], *c) for c in cols]
    out += ['"%s",' % r for r in rows]
    out[-1] = out[-1].rstrip(",")
    out.append("};")
    open("icons/srclient-%d.xpm" % s, "w").write("\n".join(out) + "\n")
# Windows: icons/srclient.ico (16, 24, 32, 48, with alpha) — the resource of srclient.exe (srclient-win.sh)
import os
big = Image.open(D % (48, 48)).convert("RGBA") if os.path.exists(D % (48, 48)) else Image.open(D % (32, 32)).convert("RGBA")
big.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), "icons", "srclient.ico"),
         sizes=[(16, 16), (24, 24), (32, 32), (48, 48)])
