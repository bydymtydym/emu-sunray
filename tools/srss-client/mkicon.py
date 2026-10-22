#!/usr/bin/env python3
# mkicon.py > sricon.h — the window icon of srclient (_NET_WM_ICON): "computer" of the Tango icon
# theme (CC0-1.0; the icon of the desktop launcher), sizes 16, 22, 24, 32, ARGB.
from PIL import Image
D = "/usr/share/icons/Tango/%dx%d/devices/computer.png"
out = ["/* sricon.h — made by mkicon.py: Tango \"computer\" (CC0-1.0), _NET_WM_ICON data: w, h, ARGB... */",
       "static const unsigned int sricon[] = {"]
for s in (16, 22, 24, 32):
    im = Image.open(D % (s, s)).convert("RGBA")
    px = ["0x%02x%02x%02x%02x" % (a, r, g, b) for r, g, b, a in im.getdata()]
    out.append("    %d, %d," % im.size)
    for i in range(0, len(px), 8):
        out.append("    " + ", ".join(px[i:i + 8]) + ",")
out.append("};")
print("\n".join(out))
