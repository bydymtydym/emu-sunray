#!/usr/bin/env python3
# srctl.py [-s SOCKET] COMMAND...  — the debug channel of srclient (-D SOCKET; the launcher:
# $XDG_RUNTIME_DIR/srclient.ctl; tcp:[HOST:]PORT — -D tcp:PORT, the Windows build). Each argument is one command (srclient.c, dcmd), without
# arguments — commands from stdin. "shot FILE.png": the DTU screen as PNG (PIL), else PPM.
#   srctl.py "click 512 400" "type user2" "key Return" "shot /tmp/s.png" state
#   srctl.py "sleep 2"  — a pause between commands (here, not in srclient)
import os, socket, sys, time

def main():
    args = sys.argv[1:]
    path = os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "srclient.ctl")
    if args[:1] == ["-s"]:
        path, args = args[1], args[2:]
    cmds = args or [l.rstrip("\n") for l in sys.stdin]
    if path.startswith("tcp:"):
        hp = path[4:].rsplit(":", 1)
        s = socket.create_connection((hp[0] if len(hp) > 1 else "127.0.0.1", int(hp[-1])))
    else:
        s = socket.socket(socket.AF_UNIX); s.connect(path)
    f = s.makefile("r")
    rc = 0
    for c in cmds:
        if not c.strip():
            continue
        if c.startswith("sleep "):
            time.sleep(float(c.split()[1])); continue
        png = None
        if c.startswith("shot ") and c.rstrip().endswith(".png"):
            png = c.split(None, 1)[1].strip(); c = "shot " + png[:-4] + ".ppm"
        s.sendall((c + "\n").encode())
        r = f.readline().rstrip("\n")
        if png and r.startswith("ok"):
            from PIL import Image
            Image.open(png[:-4] + ".ppm").save(png); os.unlink(png[:-4] + ".ppm")
        print(r)
        if not r.startswith("ok"):
            rc = 1
    return rc

if __name__ == "__main__":
    sys.exit(main())
