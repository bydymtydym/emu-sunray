#!/usr/bin/env python3
"""chaos.py — random abrupt changes for the software Sun Ray client (docs/srss-client/test-plan.md, 7).

  chaos.py [-s SOCKET] [-t MINUTES] [-q MINUTES] [--seed N] [--server-dir PATH] [--card TOKEN] DIR...

Actions (weighted, pauses 0..5 s): cards in/out (CARDS), resolution, full screen, folders DIR passed
and released (srusb "dir"/"release" through the debug channel), files on this host created,
changed, renamed, deleted, a folder deleted and made again, writes on the server (telnet, to
--server-dir/LABEL), the client frozen (SIGSTOP 1..5 s), srusb killed, typing. Every -q minutes:
quiet 20 s, then fsck-pair.sh of every passed folder still there. Log: stdout, one line per action.
The watcher (watch.sh) runs separately. Messages in English.
"""
import argparse, os, random, shutil, signal, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(os.path.dirname(HERE))
# test tokens only: a card of the user's own emulator would take their session to the test terminal.
# The first — the card of the test session (--card; c001 — root: its /Desktop is shared by all the root
# sessions, the user's too — a test user's card instead), the others — not registered
CARDS = ["MicroPayflex.0000beef0000c001", "MicroPayflex.0000dead00000bae", "MicroPayflex.0000dead00000bad"]
RES = ["1024x768", "1280x1024", "1280x900", "1600x900", "800x600"]


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


class Chaos:
    def __init__(self, o):
        self.o, self.dirs = o, [os.path.realpath(d) for d in o.dirs]
        self.passed = {}                       # path -> dirN (as srusb names it: from the state line)
        self.rnd = random.Random(o.seed)

    def ctl(self, *cmd):
        try:
            r = subprocess.run([sys.executable, os.path.join(HERE, "srctl.py"), "-s", self.o.socket, " ".join(cmd)],
                               capture_output=True, text=True, errors="backslashreplace", timeout=10)
            return r.stdout.strip()
        except subprocess.TimeoutExpired:
            return "TIMEOUT"

    def pid(self, pat):
        r = subprocess.run([os.path.join(TOP, "tools/pmatch.sh"), pat], capture_output=True, text=True)
        p = r.stdout.split()
        return int(p[0]) if p else None

    def dirn(self, path):                      # dirN of a passed folder: from the client log
        try:
            for l in reversed(open(self.o.log, errors="replace").read().splitlines()[-3000:]):
                if l.startswith("srusb> path ") and l.split(" ", 3)[3] == path:
                    return l.split()[2]
        except OSError:
            pass
        return None

    # --- actions ---
    def a_card(self):
        if self.rnd.random() < 0.4:
            log("card out", self.ctl("card out"))
        else:
            c = self.rnd.choice(CARDS); log("card in", c, self.ctl("card in", c))

    def a_res(self):
        r = self.rnd.choice(RES); log("res", r, self.ctl("res", r))

    def a_full(self):
        v = self.rnd.choice(["0", "1"]); log("full", v, self.ctl("full", v))

    def a_pass(self):
        d = self.rnd.choice(self.dirs)
        if not os.path.isdir(d):
            return
        log("pass", d, self.ctl("usb dir", d))

    def a_release(self):
        d = self.rnd.choice(self.dirs); n = self.dirn(d)
        if n:
            log("release", d, n, self.ctl("usb release", n))

    def a_hostfile(self):
        d = self.rnd.choice(self.dirs)
        if not os.path.isdir(d):
            return
        k = self.rnd.choice(["new", "change", "rename", "delete", "mkdir"])
        files = [os.path.join(r, f) for r, _, fs in os.walk(d) for f in fs if not f.startswith(".srusb")]
        try:
            if k == "new" or not files:
                p = os.path.join(d, "chaos-%06d.txt" % self.rnd.randrange(10**6))
                open(p, "w").write("chaos %s\n" % time.time())
            elif k == "change":
                p = self.rnd.choice(files); open(p, "a").write("more %s\n" % time.time())
            elif k == "rename":
                p = self.rnd.choice(files); os.rename(p, p + ".r")
            elif k == "delete":
                p = self.rnd.choice(files); os.unlink(p)
            else:
                p = os.path.join(d, "chaos-dir-%04d" % self.rnd.randrange(10**4)); os.makedirs(p, exist_ok=True)
            log("host", k, p)
        except OSError as e:
            log("host", k, "error", e)

    def a_rmdir(self):                         # the whole folder away, back after 0..10 s
        d = self.rnd.choice(self.dirs)
        if not os.path.isdir(d):
            return
        t = d + ".chaos-away"
        os.rename(d, t); log("folder away", d)
        time.sleep(self.rnd.uniform(0, 10))
        os.rename(t, d); log("folder back", d)

    def a_server(self):
        if not self.o.server_dir:
            return
        d = self.rnd.choice(self.dirs); lab = "".join(c for c in os.path.basename(d).upper() if c.isalnum() or c in "-_")[:11]
        p = "%s/%s" % (self.o.server_dir, lab)
        k = self.rnd.choice(["new", "append", "mv", "rm", "big"])
        cmd = {"new": "echo srv > %s/srv-$$.txt" % p, "append": "for f in %s/*.txt; do echo add >> \"$f\"; break; done" % p,
               "mv": "for f in %s/*.txt; do mv \"$f\" \"$f.m\"; break; done" % p,
               "rm": "for f in %s/srv-*.txt %s/*.m; do rm -f \"$f\"; break; done" % (p, p),
               "big": "dd if=/dev/zero of=%s/srv-big.bin bs=64k count=80 2>/dev/null" % p}[k]
        subprocess.Popen(["timeout", "60", "expect", os.path.join(TOP, "tools/telnet.exp"), self.o.ip, "root",
                          "[ -d %s ] && { %s; }" % (p, cmd)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        log("server", k, p)

    def a_freeze(self):
        p = self.pid(self.o.client)
        if p:
            t = self.rnd.uniform(1, 5); os.kill(p, signal.SIGSTOP); log("freeze", p, "%.1fs" % t)
            time.sleep(t); os.kill(p, signal.SIGCONT)

    def a_killusb(self):
        p = self.pid(self.o.usb)
        if p and self.rnd.random() < 0.3:
            os.kill(p, signal.SIGKILL); log("kill -9 srusb", p)

    def a_type(self):
        log("type", self.ctl("type", self.rnd.choice(["hello", "Привет", "ls -la", "x" * 40])))

    def quiet_check(self):
        # the folders are on the server only in the session of the test card: in, passed again
        log("quiet: test card in, folders passed, 40 s, then fsck-pair")
        self.ctl("card in", CARDS[0]); time.sleep(10)
        for d in self.dirs:
            if os.path.isdir(d):
                self.ctl("usb dir", d)               # passed already: srusb says so
        time.sleep(30)
        for d in self.dirs:
            if not os.path.isdir(d) or not self.dirn(d) or not self.o.server_dir:
                continue
            lab = "".join(c for c in os.path.basename(d).upper() if c.isalnum() or c in "-_")[:11]
            r = subprocess.run([os.path.join(HERE, "fsck-pair.sh"), d, "%s/%s" % (self.o.server_dir, lab), self.o.ip],
                               capture_output=True, text=True, errors="backslashreplace")
            log("fsck-pair", d, r.stdout.strip().splitlines()[0] if r.stdout.strip() else r.stderr.strip())

    def run(self):
        acts = [(self.a_card, 8), (self.a_res, 3), (self.a_full, 2), (self.a_pass, 6), (self.a_release, 4),
                (self.a_hostfile, 10), (self.a_rmdir, 2), (self.a_server, 6), (self.a_freeze, 2),
                (self.a_killusb, 1), (self.a_type, 3)]
        fs, ws = zip(*acts)
        end = time.time() + self.o.minutes * 60; nextq = time.time() + self.o.quiet * 60
        while time.time() < end:
            if self.ctl("state") in ("TIMEOUT", "") and not self.pid(self.o.client):
                log("CLIENT GONE: stop"); return 1
            self.rnd.choices(fs, ws)[0]()
            time.sleep(self.rnd.uniform(0, 5))
            if time.time() >= nextq:
                self.quiet_check(); nextq = time.time() + self.o.quiet * 60
        self.quiet_check()
        return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-s", "--socket", default=os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "srclient.ctl"))
    # no default: the default log is the user's emulator — dirN of passed folders would be looked up there
    # (nothing found: releases and the integrity checks silently skipped)
    ap.add_argument("-l", "--log", required=True, help="the log of the client under test (its dirN of folders)")
    ap.add_argument("-t", "--minutes", type=float, default=120)
    ap.add_argument("-q", "--quiet", type=float, default=5)
    ap.add_argument("--seed", type=int, default=int(time.time()))
    ap.add_argument("--server-dir", default="/rmdisk/root", help="where the folders are mounted on the server "
                    "(a user of USB_ZONE: /zone/level0/root/rmdisk/NAME)")
    ap.add_argument("--card", default=CARDS[0], help="the card of the test session (registered to a test user)")
    ap.add_argument("--ip", default="10.0.0.34")
    ap.add_argument("--client", default="srclient-asan", help="pmatch pattern of the client under test (not the user's!)")
    ap.add_argument("--usb", default="srusb -c -n 080020fe00c2", help="pmatch pattern of its srusb")
    ap.add_argument("dirs", nargs="+")
    o = ap.parse_args()
    sys.stdout.reconfigure(errors="backslashreplace")   # file names of odd/: not UTF-8 (surrogates)
    CARDS[0] = o.card
    log("seed", o.seed, "card", o.card)
    sys.exit(Chaos(o).run())


if __name__ == "__main__":
    main()
