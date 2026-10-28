/*
 * srser.c — the serial port of the terminal (included by srusb.c): a tty of this host (-s DEV, e.g.
 * /dev/ttyUSB0) or a pseudo-terminal (-s pty[:LINK]: its slave is linked as LINK, by default
 * $XDG_RUNTIME_DIR/srserial) is serial port "a" of the session ($UTDEVROOT/dev/term/a on the
 * server, utseriald). SR_SERIAL in the environment — the same as -s; "serial SPEC" on stdin (-c, the
 * window) — another one at any time (SPEC: a path, pty[:LINK], tcp:HOST:PORT or off). Off: the port
 * stays on the server (a DTU always has it), with nothing attached. tcp:HOST:PORT — a TCP stream as
 * the line (e.g. the serial port of a virtual machine: libvirt <serial type='tcp'>, protocol raw);
 * connected again 3 s after it drops.
 * Protocol (records of a DTU: docs/srss-client/notes.md, "Serial port"):
 *   TCP 7011: "device ... bus=ser addr=0" and "unit ... unitid=0" at connect; "allocate ... bus=ser" —
 *   the same with the owner; the 7777 connection closed — again without the owner (twice, as a DTU).
 *   TCP 7777: a connection per open of the port, "UT" messages: op [4], data length [6], command
 *   [10], value [12] (u32):
 *     1002 control: 0001 speed (B-code of Solaris), 0002 char size, 0003 stop bits, 0004 parity
 *       (0 none, 1 odd, 2 even), 0006 RTS/CTS, 0007/0008 XOFF/XON chars, 0009 XON/XOFF, 000a flush
 *       (1 in, 2 out, 3 both), 000c/000d raise/drop modem lines (TIOCM bits), 000e modem lines
 *       (4 bytes back), 000f drain; the answer: the header with value 0
 *     1003 data to the port: the whole message back (here: when the data is written to the port —
 *       a slow reader of this host holds the server back)
 *     1004 read up to [6] bytes: answered when data comes; an empty answer releases it (close)
 *     1001 0c08 (close): value fff0fffc back, then the pending read empty; 0b08 — no answer
 * A pseudo-terminal (and a TCP stream) keeps the server's settings to itself (the program on the slave sets its own);
 * its modem lines: DTR/RTS as the server set them, CTS, DSR and DCD always on; "drained" — when the
 * program has read all (or reads nothing for SER_STALL s); a flush drops only the input. Output the
 * pty does not take for SER_STALL s (nobody reads it) is dropped, as by a wire with nothing attached.
 * What comes from a pty or a TCP stream while the port is not open on the server is thrown away, as
 * by a closed port: kept, it came all at once at the next open, before the program there turned the
 * echo off, and went back to the line (a login on the other end took its own prompts as input).
 */
#include <termios.h>

static void csend(struct cl *c, unsigned char *m, int n);
static char *ser_dev, ser_spec[300], ser_link[300], ser_path[300];
static int ser_announced;
static int ser_fd = -1, ser_pty, ser_tcp, ser_slave = -1, ser_cl = -1, ser_rd;
static time_t ser_tcp_t; static int ser_tcp_err;           /* tcp: the last try to connect, its error told */
#define SER_VIRT (ser_pty || ser_tcp)                      /* not a tty of this host: no termios, lines made up */
static unsigned ser_mbits;               /* a pseudo-terminal: DTR/RTS as set by the server */
/* output: data not yet written to the port, the answers waiting for it (1003 back, 000f drain) */
#define SER_Q 65536
#define SER_NA 160
static unsigned char ser_q[SER_Q]; static int ser_qn;
static struct { unsigned char m[16 + 1024]; int n, end; } ser_a[SER_NA]; static int ser_na;
#define SER_STALL 5
static int ser_inq = -1; static time_t ser_inq_t;          /* a pty draining: unread bytes, since when */
static time_t ser_wr_t;                                    /* the last write the port took */
static int ser_stalled;                                    /* a pty nobody reads: output dropped until it takes again */
/* the output not written dropped: the answers waiting for it go back */
static void ser_drop(void)
{
    int i;
    for (i = 0; i < ser_na; i++) ser_a[i].end = 0;
    ser_qn = 0;
}

/* a pseudo-terminal: has the program on the slave read all we gave it? a TCP stream: has the other
   end taken all (the send queue empty)? */
static int ser_pty_drained(void)
{
    int q = 0;
    if (ser_tcp ? ser_fd < 0 || ioctl(ser_fd, TIOCOUTQ, &q) < 0 || q == 0
                : ser_slave < 0 || ioctl(ser_slave, TIOCINQ, &q) < 0 || q == 0) { ser_inq = -1; return 1; }
    if (q != ser_inq) { ser_inq = q; ser_inq_t = time(0); return 0; }
    if (time(0) - ser_inq_t < SER_STALL) return 0;
    logm("serial: the program on %s reads nothing (%d bytes unread): drained anyway", ser_path, q);
    ser_inq = -1; return 1;
}

static speed_t ser_speed(unsigned b)
{
    static const speed_t sp[] = { B0, B50, B75, B110, B134, B150, B200, B300, B600, B1200, B1800,
        B2400, B4800, B9600, B19200, B38400, B57600, B57600, B115200, B115200, B230400, B230400,
        B460800 };                       /* 76800, 153600, 307200 (17, 19, 21): the next lower */
    return b < sizeof sp / sizeof sp[0] ? sp[b] : B9600;
}

static void ser_raw(int fd)
{
    struct termios t;
    if (tcgetattr(fd, &t) < 0) return;
    cfmakeraw(&t); t.c_cflag |= CLOCAL | CREAD; t.c_cc[VMIN] = 1; t.c_cc[VTIME] = 0;
    cfsetispeed(&t, B9600); cfsetospeed(&t, B9600);
    tcsetattr(fd, TCSANOW, &t);
}

/* tcp:HOST:PORT — connect (at most 1 s) */
static void ser_tcp_connect(void)
{
    char h[300], *c; struct addrinfo hi, *ai = 0; int fd = -1, one = 1, e = 0;
    ser_tcp_t = time(0);
    snprintf(h, sizeof h, "%s", ser_spec + 4);
    if (!(c = strrchr(h, ':'))) { e = EINVAL; goto fail; }
    *c++ = 0;
    memset(&hi, 0, sizeof hi); hi.ai_family = AF_UNSPEC; hi.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(h, c, &hi, &ai) || !ai) { e = EHOSTUNREACH; goto fail; }
    if ((fd = socket(ai->ai_family, SOCK_STREAM, 0)) < 0) { e = errno; goto fail; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    if (connect(fd, ai->ai_addr, ai->ai_addrlen) < 0) {
        struct pollfd p; socklen_t l = sizeof e;
        if (errno != EINPROGRESS) { e = errno; goto fail; }
        p.fd = fd; p.events = POLLOUT;
        if (poll(&p, 1, 1000) <= 0) { e = ETIMEDOUT; goto fail; }
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &l);
        if (e) goto fail;
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    freeaddrinfo(ai);
    ser_fd = fd; ser_tcp_err = 0;
    snprintf(ser_path, sizeof ser_path, "%s", ser_spec + 4);
    logm("serial: tcp %s connected", ser_path); event("ser tcp %s", ser_path);
    return;
fail:
    if (fd >= 0) close(fd);
    if (ai) freeaddrinfo(ai);
    if (!ser_tcp_err) {                                      /* told once, then tried every 3 s */
        logm("serial: tcp %s: %s", ser_spec + 4, strerror(e));
        event("note sernodev\t%s\t%s", ser_spec, strerror(e));
    }
    ser_tcp_err = 1;
}
/* tcp: connected again after a drop */
static void ser_tick(void)
{
    if (ser_tcp && ser_fd < 0 && time(0) - ser_tcp_t >= 3) ser_tcp_connect();
}

/* the port of this host behind the terminal's port: SPEC — a path, pty[:LINK], tcp:HOST:PORT or off */
static void ser_switch(const char *spec)
{
    if (ser_pty) {                                          /* the old one away */
        if (ser_slave >= 0) close(ser_slave);
        if (ser_fd >= 0) close(ser_fd);
        if (ser_link[0]) unlink(ser_link);
        ser_slave = ser_fd = -1; ser_pty = 0; ser_link[0] = 0;
    } else if (ser_fd >= 0) { close(ser_fd); ser_fd = -1; }
    ser_tcp = 0;
    ser_drop(); ser_path[0] = 0;
    snprintf(ser_spec, sizeof ser_spec, "%s", spec && strcmp(spec, "off") ? spec : "");
    ser_dev = ser_spec[0] ? ser_spec : 0;
    if (!ser_dev) { logm("serial: off"); event("ser off"); return; }
    if (!strncmp(ser_dev, "tcp:", 4)) {                     /* a TCP stream */
        ser_tcp = 1; ser_tcp_err = 0; ser_tcp_connect();
    } else if (strncmp(ser_dev, "pty", 3) || (ser_dev[3] && ser_dev[3] != ':')) {  /* a tty of this host */
        snprintf(ser_path, sizeof ser_path, "%s", ser_dev);
        logm("serial: %s", ser_path); event("ser dev %s", ser_path);
        if (ser_cl >= 0) {                                   /* the server has the port open: at once */
            if ((ser_fd = open(ser_path, O_RDWR | O_NOCTTY | O_NONBLOCK)) < 0) {
                logm("serial: %s: %s", ser_path, strerror(errno));
                event("note sernodev\t%s\t%s", ser_path, strerror(errno));
            } else ser_raw(ser_fd);
        }
    } else {
        if (ser_dev[3] == ':' && ser_dev[4]) snprintf(ser_link, sizeof ser_link, "%s", ser_dev + 4);
        else snprintf(ser_link, sizeof ser_link, "%s/srserial", getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/tmp");
        if ((ser_fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK)) < 0 || grantpt(ser_fd) < 0 || unlockpt(ser_fd) < 0) {
            logm("serial: pty: %s", strerror(errno));
            event("note sernodev\tpty\t%s", strerror(errno));
            if (ser_fd >= 0) close(ser_fd);
            ser_fd = -1; ser_dev = 0; ser_link[0] = 0; return;
        }
        snprintf(ser_path, sizeof ser_path, "%s", ptsname(ser_fd));
        /* our own open of the slave: the master does not get EIO/HUP while no program has it open */
        if ((ser_slave = open(ser_path, O_RDWR | O_NOCTTY)) >= 0) ser_raw(ser_slave);
        ser_pty = 1;
        unlink(ser_link);
        if (symlink(ser_path, ser_link) < 0) logm("serial: link %s: %s", ser_link, strerror(errno));
        logm("serial: pty %s (link %s)", ser_path, ser_link);
        event("ser pty %s %s", ser_path, ser_link);
    }
    if (dm >= 0 && !ser_announced) ser_announce();          /* on now: the server learns of the port */
}
static void ser_init(void)
{
    if (!ser_dev && getenv("SR_SERIAL") && *getenv("SR_SERIAL")) ser_dev = getenv("SR_SERIAL");
    if (ser_dev) ser_switch(ser_dev);
}

static void ser_line(const char *owner, const char *uid)
{
    char l[400];
    if (owner)
        sprintf(l, "device term=IEEE802.%s bus=ser addr=0 nunits=1 termip=%s callme=dtu owner=%s uid=%s "
                "lease=none fda=no t=%x\nunit term=IEEE802.%s bus=ser addr=0 unitid=0 owner=%s uid=%s "
                "lease=none fda=no t=%x\n", SN, termip, owner, uid, tsec(), SN, owner, uid, tsec());
    else
        sprintf(l, "device term=IEEE802.%s bus=ser addr=0 nunits=1 termip=%s callme=dtu owner fda=no t=%x\n"
                "unit term=IEEE802.%s bus=ser addr=0 unitid=0 owner fda=no t=%x\n", SN, termip, tsec(), SN, tsec());
    dmsend(l);
}
static void ser_announce(void) { ser_announced = ser_dev != 0; if (ser_dev) ser_line(0, 0); }

/* "allocate ... bus=ser": the server opens the port */
static void ser_allocate(const char *l)
{
    char owner[64], uid[16];
    if (!ser_announced) return;
    kv(l, "owner", owner, sizeof owner); kv(l, "uid", uid, sizeof uid);
    ser_line(owner, uid);
    if (!SER_VIRT && ser_fd < 0 && ser_path[0]) {          /* off: nothing attached */
        if ((ser_fd = open(ser_path, O_RDWR | O_NOCTTY | O_NONBLOCK)) < 0) {
            logm("serial: %s: %s", ser_path, strerror(errno));
            event("note sernodev\t%s\t%s", ser_path, strerror(errno));
        } else ser_raw(ser_fd);
    }
}

static void ser_closed(void)
{
    logm("serial: closed by the server");
    ser_cl = -1; ser_rd = 0; ser_na = 0;
    if (ser_qn) { logm("serial: %d bytes not written to the port dropped", ser_qn); ser_qn = 0; }
    if (!SER_VIRT && ser_fd >= 0) { close(ser_fd); ser_fd = -1; }
    ser_line(0, 0); ser_line(0, 0);
}

/* the queued output to the port as far as it takes it; the answers whose data is written go back */
static void ser_flush_out(void)
{
    int w, i, k;
    while (ser_qn > 0 && ser_fd >= 0) {
        if ((w = write(ser_fd, ser_q, ser_qn)) <= 0) {
            if (w < 0 && errno != EAGAIN && errno != EINTR) { logm("serial: write: %s", strerror(errno)); ser_drop(); }
            break;
        }
        memmove(ser_q, ser_q + w, ser_qn - w); ser_qn -= w;
        for (i = 0; i < ser_na; i++) ser_a[i].end -= w;
        ser_wr_t = time(0);
        if (ser_stalled) { logm("serial: %s is read again (%lu bytes dropped)", ser_path, (unsigned long)ser_stalled - 1); ser_stalled = 0; }
    }
    if (ser_qn && SER_VIRT && (ser_stalled || time(0) - ser_wr_t >= SER_STALL)) {   /* nobody reads the pty */
        if (!ser_stalled) { logm("serial: the program on %s reads nothing: output dropped", ser_path); ser_stalled = 1; }
        ser_stalled += ser_qn;
        ser_drop();
    }
    if (ser_fd < 0) ser_drop();                             /* off or no device: nothing attached */
    for (k = 0; k < ser_na && ser_a[k].end <= 0; k++) {
        if (ser_a[k].n == 16 && g16(ser_a[k].m + 10) == 0x0f && ser_fd >= 0) {        /* drain */
            if (SER_VIRT) { if (!ser_pty_drained()) break; }
            else tcdrain(ser_fd);
        }
        if (verbose) logm("7777> serial op %04x cmd %04x (written, %d queued)", g16(ser_a[k].m + 4), g16(ser_a[k].m + 10), ser_qn);
        if (ser_cl >= 0) csend(&cls[ser_cl], ser_a[k].m, ser_a[k].n);
    }
    if (k) { memmove(ser_a, ser_a + k, (ser_na - k) * sizeof ser_a[0]); ser_na -= k; }
}
/* an answer after the data queued so far (at once if nothing is queued) */
static void ser_answer_after(const unsigned char *m, int n)
{
    if (ser_na == SER_NA) { logm("serial: too many answers waiting, the oldest sent"); ser_a[0].end = 0; ser_flush_out(); }
    memcpy(ser_a[ser_na].m, m, n); ser_a[ser_na].n = n; ser_a[ser_na].end = ser_qn; ser_na++;
    ser_flush_out();
}
static void ser_queue(const unsigned char *d, int n)
{
    if (!ser_qn) ser_wr_t = time(0);
    if (n > SER_Q - ser_qn) { logm("serial: output queue full, %d bytes dropped", n - (SER_Q - ser_qn)); n = SER_Q - ser_qn; }
    memcpy(ser_q + ser_qn, d, n); ser_qn += n;
}

static void ser_set(unsigned cmd, unsigned long v)
{
    struct termios t; int b;
    if (ser_fd < 0) return;
    if (cmd == 0x0c || cmd == 0x0d) {                       /* modem lines on / off */
        b = v & (TIOCM_DTR | TIOCM_RTS);
        if (SER_VIRT) { if (cmd == 0x0c) ser_mbits |= b; else ser_mbits &= ~b; }
        else ioctl(ser_fd, cmd == 0x0c ? TIOCMBIS : TIOCMBIC, &b);
        return;
    }
    if (cmd == 0x0a) {                                      /* flush: 1 input, 2 output, 3 both */
        if (ser_pty && v & 1) tcflush(ser_fd, TCIFLUSH);    /* what the program has stays */
        if (SER_VIRT) return;
        tcflush(ser_fd, v == 1 ? TCIFLUSH : v == 2 ? TCOFLUSH : TCIOFLUSH);
        if (v & 2) ser_drop();
        return;
    }
    if (SER_VIRT || tcgetattr(ser_fd, &t) < 0) return;
    switch (cmd) {
    case 0x01: cfsetispeed(&t, ser_speed(v)); cfsetospeed(&t, ser_speed(v)); break;
    case 0x02: t.c_cflag = (t.c_cflag & ~CSIZE) | (v == 5 ? CS5 : v == 6 ? CS6 : v == 7 ? CS7 : CS8); break;
    case 0x03: if (v == 2) t.c_cflag |= CSTOPB; else t.c_cflag &= ~CSTOPB; break;
    case 0x04: t.c_cflag &= ~(PARENB | PARODD);
               if (v == 1) t.c_cflag |= PARENB | PARODD; else if (v == 2) t.c_cflag |= PARENB; break;
    case 0x06: if (v) t.c_cflag |= CRTSCTS; else t.c_cflag &= ~CRTSCTS; break;
    case 0x07: t.c_cc[VSTOP] = v; break;
    case 0x08: t.c_cc[VSTART] = v; break;
    case 0x09: if (v) t.c_iflag |= IXON; else t.c_iflag &= ~IXON; break;
    default: return;
    }
    tcsetattr(ser_fd, TCSANOW, &t);
}

static void ser_read_answer(int k, const unsigned char *d)
{
    unsigned char o[16 + 1024];
    memset(o, 0, 16); o[0] = 'U'; o[1] = 'T'; p16(o + 2, 16 + k); p16(o + 4, 0x1004); p16(o + 6, k);
    if (k) memcpy(o + 16, d, k);
    csend(&cls[ser_cl], o, 16 + k);
    ser_rd = 0;
}

static void ser_message(struct cl *c, unsigned char *m, int n)
{
    unsigned char o[1100]; int op = g16(m + 4), len = g16(m + 6); unsigned cmd = g16(m + 10);
    unsigned long v = (unsigned long)g16(m + 12) << 16 | g16(m + 14);
    if (ser_cl != c - cls) { ser_cl = c - cls; ser_rd = 0; logm("serial: opened by the server"); }
    if (verbose) logm("7777< serial op %04x len %d cmd %04x value %lx", op, len, cmd, v);
    memcpy(o, m, 16);
    if (op == 0x1002) {
        ser_set(cmd, v);
        p32(o + 12, 0);
        if (cmd == 0x0e) {                                   /* modem lines */
            int b = 0;
            if (SER_VIRT) b = ser_mbits | (ser_fd >= 0 ? TIOCM_CTS | TIOCM_CAR | TIOCM_DSR : 0);
            else if (ser_fd >= 0) ioctl(ser_fd, TIOCMGET, &b);
            p16(o + 2, 20); p16(o + 6, 4); p32(o + 16, b & 0x1ff);
            csend(c, o, 20);
        } else if (cmd == 0x0f) { p16(o + 2, 16); p16(o + 6, 0); ser_answer_after(o, 16); }   /* drain */
        else { p16(o + 2, 16); p16(o + 6, 0); csend(c, o, 16); }
    } else if (op == 0x1003) {                               /* data: back when written to the port */
        if (len > n - 16) len = n - 16;
        if (len > 1024) len = 1024;
        memcpy(o + 16, m + 16, len); p16(o + 2, 16 + len);
        ser_queue(m + 16, len);
        ser_answer_after(o, 16 + len);
    } else if (op == 0x1004) {                               /* read: held until data comes */
        ser_rd = len > 1024 ? 1024 : len;
    } else if (op == 0x1001) {
        if (cmd == 0x0c08) {
            p32(o + 12, 0xfff0fffcUL); p16(o + 2, 16); csend(c, o, 16);
            if (ser_rd) ser_read_answer(0, 0);
        }
    }
}

/* the port readable and a read pending: the data to the server */
static void ser_input(void)
{
    unsigned char d[1024]; int k, idle = ser_cl < 0;      /* idle: not open on the server */
    if (ser_fd < 0 || (!idle && !ser_rd)) return;
    if ((k = read(ser_fd, d, idle ? (int)sizeof d : ser_rd)) > 0) {
        if (!idle) ser_read_answer(k, d);
        else if (verbose) logm("serial: not open on the server, %d bytes thrown away", k);
    }
    else if (ser_tcp && (k == 0 || (errno != EAGAIN && errno != EINTR))) {   /* the other end has gone */
        logm("serial: tcp %s: closed by the other end, connecting again", ser_path);
        close(ser_fd); ser_fd = -1; ser_tcp_t = time(0); ser_tcp_err = 0;
    }
    else if (k < 0 && errno != EAGAIN && errno != EINTR) logm("serial: read: %s", strerror(errno));
}
