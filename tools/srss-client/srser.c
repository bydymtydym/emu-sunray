/*
 * srser.c — the serial port of the terminal (included by srusb.c): a tty of this host (-s DEV, e.g.
 * /dev/ttyUSB0) or a pseudo-terminal (-s pty[:LINK]: its slave is linked as LINK, by default
 * $XDG_RUNTIME_DIR/srserial) is serial port "a" of the session ($UTDEVROOT/dev/term/a on the
 * server, utseriald). SR_SERIAL in the environment — the same as -s; "serial SPEC" on stdin (-c, the
 * window) — another one at any time (SPEC: a path, pty[:LINK], tcp:HOST:PORT or off). Off: the port
 * stays on the server (a DTU always has it), with nothing attached. tcp:HOST:PORT — a TCP stream as
 * the line (e.g. the serial port of a virtual machine: libvirt <serial type='tcp'>, protocol raw);
 * connected again 3 s after it drops. Windows (srusbw.c): SPEC — COM3 (a COM port), \\.\pipe\NAME (a
 * named pipe: the serial port of a virtual machine — Hyper-V, VirtualBox "host pipe"; connected
 * again 3 s after it drops, as TCP), tcp:HOST:PORT or off; no pty. A COM port and a pipe are read and
 * written without waiting, the main loop looks at them every 20 ms.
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
#ifndef _WIN32
#include <termios.h>
#endif

static void csend(struct cl *c, unsigned char *m, int n);
static char *ser_dev, ser_spec[300], ser_link[300], ser_path[300];
static int ser_announced;
static int ser_fd = -1, ser_pty, ser_tcp, ser_cl = -1, ser_rd;
static time_t ser_tcp_t; static int ser_tcp_err;           /* tcp: the last try to connect, its error told */
#define SER_VIRT (ser_pty || ser_tcp || SER_PIPE)          /* not a tty of this host: no termios, lines made up */
static unsigned ser_mbits;               /* a pseudo-terminal (Windows: any): DTR/RTS as set by the server */
/* output: data not yet written to the port, the answers waiting for it (1003 back, 000f drain) */
#define SER_Q 65536
#define SER_NA 160
static unsigned char ser_q[SER_Q]; static int ser_qn;
static struct { unsigned char m[16 + 1024]; int n, end; } ser_a[SER_NA]; static int ser_na;
#define SER_STALL 5
static time_t ser_wr_t;                                    /* the last write the port took */
static int ser_stalled;                                    /* a pty nobody reads: output dropped until it takes again */

/* the output not written dropped: the answers waiting for it go back */
static void ser_drop(void)
{
    int i;
    for (i = 0; i < ser_na; i++) ser_a[i].end = 0;
    ser_qn = 0;
}

/* ---------- the port of this host: the platform's part ---------- */
#ifndef _WIN32
#define SER_ON (ser_fd >= 0)
#define SER_ERR errno
#define SER_PIPE 0
#define ser_err strerror
#define SER_EINVAL EINVAL
#define SER_EHOST EHOSTUNREACH
#define SER_ETIMEDOUT ETIMEDOUT
#define ser_read(d, n) read(ser_fd, (d), (n))
#define ser_write(d, n) write(ser_fd, (d), (n))
#define ser_drain() tcdrain(ser_fd)
static void ser_shut(void) { if (ser_fd >= 0) close(ser_fd); ser_fd = -1; }

static int ser_slave = -1;                                 /* a pty: our own open of its slave */
static int ser_inq = -1; static time_t ser_inq_t;          /* a pty draining: unread bytes, since when */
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
static int ser_dev_open(void)            /* ser_path: a tty of this host, raw; -1 — errno */
{
    if ((ser_fd = open(ser_path, O_RDWR | O_NOCTTY | O_NONBLOCK)) < 0) return -1;
    ser_raw(ser_fd);
    return 0;
}
static int ser_lines(void) { int b = 0; ioctl(ser_fd, TIOCMGET, &b); return b; }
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
#else
/* Windows: a COM port (COM3 — \\.\COM3) or a named pipe — ser_h; TCP — ser_fd. Modem lines as Solaris
   TIOCM; DTR/RTS of a COM port — as set by the server (Windows does not tell them) */
#define TIOCM_DTR 0x002
#define TIOCM_RTS 0x004
#define TIOCM_CTS 0x020
#define TIOCM_CAR 0x040
#define TIOCM_RNG 0x080
#define TIOCM_DSR 0x100
static HANDLE ser_h = INVALID_HANDLE_VALUE; static int ser_pipe;
#define SER_ON (ser_fd >= 0 || ser_h != INVALID_HANDLE_VALUE)
#define SER_ERR (int)GetLastError()
#define SER_PIPE ser_pipe
#define SER_EINVAL WSAEINVAL
#define SER_EHOST WSAHOST_NOT_FOUND
#define SER_ETIMEDOUT WSAETIMEDOUT
static int ser_pty_drained(void) { return 1; }   /* a TCP stream or a pipe: taken is drained */
static const char *ser_err(int e)
{
    static char b[200]; int n;
    n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, 0, e, MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT), b, sizeof b, 0);
    if (!n) n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, 0, e, 0, b, sizeof b, 0);
    while (n > 0 && (b[n - 1] == '\r' || b[n - 1] == '\n' || b[n - 1] == '.' || b[n - 1] == ' ')) b[--n] = 0;
    if (!n) snprintf(b, sizeof b, "error %d", e);
    return b;
}
static void ser_shut(void)
{
    if (ser_fd >= 0) sk_close(ser_fd);
    if (ser_h != INVALID_HANDLE_VALUE) CloseHandle(ser_h);
    ser_fd = -1; ser_h = INVALID_HANDLE_VALUE;
}
static int ser_dev_open(void)            /* ser_path: raw 9600 8N1, DTR and RTS on; -1 — GetLastError */
{
    char p[320]; wchar_t w[320]; DCB d; COMMTIMEOUTS t;
    snprintf(p, sizeof p, "%s%s", strncmp(ser_path, "\\\\.\\", 4) ? "\\\\.\\" : "", ser_path);
    MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 320);
    if ((ser_h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0)) == INVALID_HANDLE_VALUE) return -1;
    if (ser_pipe) { DWORD m = PIPE_READMODE_BYTE | PIPE_NOWAIT; SetNamedPipeHandleState(ser_h, &m, 0, 0); return 0; }
    memset(&d, 0, sizeof d); d.DCBlength = sizeof d; GetCommState(ser_h, &d);
    d.BaudRate = 9600; d.ByteSize = 8; d.Parity = NOPARITY; d.StopBits = ONESTOPBIT; d.fBinary = 1; d.fParity = 0;
    d.fOutxCtsFlow = d.fOutxDsrFlow = d.fDsrSensitivity = d.fOutX = d.fInX = d.fErrorChar = d.fNull = d.fAbortOnError = 0;
    d.fDtrControl = DTR_CONTROL_ENABLE; d.fRtsControl = RTS_CONTROL_ENABLE; ser_mbits = TIOCM_DTR | TIOCM_RTS;
    SetCommState(ser_h, &d);
    memset(&t, 0, sizeof t); t.ReadIntervalTimeout = MAXDWORD;   /* a read: what has come, at once */
    t.WriteTotalTimeoutConstant = 20;                            /* a write: what it takes in 20 ms */
    SetCommTimeouts(ser_h, &t);
    return 0;
}
/* as read(2), write(2) without waiting: >0; -1 errno EAGAIN — nothing now, else an error; a read 0 —
   the other end has gone (TCP, a pipe). A COM port failing (the adapter pulled out) is closed */
static int ser_read(unsigned char *d, int n)
{
    DWORD k = 0;
    if (ser_tcp) { int r = recv(ser_fd, (char *)d, n, 0); if (r < 0) errno = WSAGetLastError() == WSAEWOULDBLOCK ? EAGAIN : EIO; return r; }
    if (ser_pipe) {
        if (!PeekNamedPipe(ser_h, 0, 0, 0, &k, 0)) return 0;
        if (!k) { errno = EAGAIN; return -1; }
        if (k < (DWORD)n) n = k;
    }
    if (!ReadFile(ser_h, d, n, &k, 0)) {
        int e = SER_ERR;
        if (ser_pipe) return 0;
        logm("serial: %s: %s", ser_path, ser_err(e)); event("note sernodev\t%s\t%s", ser_path, ser_err(e));
        ser_shut(); errno = EAGAIN; return -1;
    }
    if (!k) { errno = EAGAIN; return -1; }
    return k;
}
static int ser_write(const unsigned char *d, int n)
{
    DWORD k = 0;
    if (ser_tcp) { int r = send(ser_fd, (const char *)d, n, 0); if (r < 0) errno = WSAGetLastError() == WSAEWOULDBLOCK ? EAGAIN : EIO; return r; }
    if (!WriteFile(ser_h, d, n, &k, 0) && !k && GetLastError() != ERROR_SEM_TIMEOUT) { errno = EIO; return -1; }
    if (!k) { errno = EAGAIN; return -1; }
    return k;
}
static void ser_drain(void) { if (!SER_VIRT && ser_h != INVALID_HANDLE_VALUE) FlushFileBuffers(ser_h); }
static int ser_lines(void)
{
    DWORD s = 0;
    GetCommModemStatus(ser_h, &s);
    return ser_mbits | (s & MS_CTS_ON ? TIOCM_CTS : 0) | (s & MS_DSR_ON ? TIOCM_DSR : 0) | (s & MS_RING_ON ? TIOCM_RNG : 0) |
           (s & MS_RLSD_ON ? TIOCM_CAR : 0);
}
static void ser_set(unsigned cmd, unsigned long v)
{
    static const unsigned bd[] = { 0, 50, 75, 110, 134, 150, 200, 300, 600, 1200, 1800, 2400, 4800, 9600, 19200,
        38400, 57600, 76800, 115200, 153600, 230400, 307200, 460800 };   /* the B-codes of Solaris */
    DCB d; int b;
    if (!SER_ON) return;
    if (cmd == 0x0c || cmd == 0x0d) {                       /* modem lines on / off */
        b = v & (TIOCM_DTR | TIOCM_RTS);
        if (cmd == 0x0c) ser_mbits |= b; else ser_mbits &= ~b;
        if (SER_VIRT) return;
        if (b & TIOCM_DTR) EscapeCommFunction(ser_h, cmd == 0x0c ? SETDTR : CLRDTR);
        if (b & TIOCM_RTS) EscapeCommFunction(ser_h, cmd == 0x0c ? SETRTS : CLRRTS);
        return;
    }
    if (SER_VIRT) return;
    if (cmd == 0x0a) {                                      /* flush: 1 input, 2 output, 3 both */
        PurgeComm(ser_h, (v & 1 ? PURGE_RXCLEAR : 0) | (v & 2 ? PURGE_TXCLEAR : 0));
        if (v & 2) ser_drop();
        return;
    }
    memset(&d, 0, sizeof d); d.DCBlength = sizeof d;
    if (!GetCommState(ser_h, &d)) return;
    switch (cmd) {
    case 0x01: if (!v) { EscapeCommFunction(ser_h, CLRDTR); ser_mbits &= ~TIOCM_DTR; }   /* B0: hang up */
               else if (v < sizeof bd / sizeof bd[0]) d.BaudRate = bd[v];
               break;
    case 0x02: d.ByteSize = v >= 5 && v <= 8 ? v : 8; break;
    case 0x03: d.StopBits = v == 2 ? TWOSTOPBITS : ONESTOPBIT; break;
    case 0x04: d.Parity = v == 1 ? ODDPARITY : v == 2 ? EVENPARITY : NOPARITY; d.fParity = v == 1 || v == 2; break;
    case 0x06: d.fOutxCtsFlow = !!v; break;
    case 0x07: d.XoffChar = v; break;
    case 0x08: d.XonChar = v; break;
    case 0x09: d.fOutX = !!v; break;
    default: return;
    }
    d.fDtrControl = ser_mbits & TIOCM_DTR ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;   /* as the server set them */
    d.fRtsControl = d.fOutxCtsFlow ? RTS_CONTROL_HANDSHAKE : ser_mbits & TIOCM_RTS ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
    if (!SetCommState(ser_h, &d) && verbose) logm("serial: %s: settings %04x %lu: %s", ser_path, cmd, v, ser_err(SER_ERR));
}
static void ser_pipe_open(void)          /* a pipe: connected again 3 s after it drops, as TCP */
{
    ser_tcp_t = time(0);
    if (ser_dev_open() < 0) {
        int e = SER_ERR;
        if (!ser_tcp_err) { logm("serial: %s: %s", ser_path, ser_err(e)); event("note sernodev\t%s\t%s", ser_path, ser_err(e)); }
        ser_tcp_err = 1; return;
    }
    ser_tcp_err = 0;
    logm("serial: pipe %s connected", ser_path); event("ser dev %s", ser_path);
}
#endif

/* tcp:HOST:PORT — connect (at most 1 s) */
static void ser_tcp_connect(void)
{
    char h[300], *c; struct addrinfo hi, *ai = 0; int fd = -1, one = 1, e = 0;
    ser_tcp_t = time(0);
    snprintf(h, sizeof h, "%s", ser_spec + 4);
#ifdef _WIN32
    u_long nb = 1;
#endif
    if (!(c = strrchr(h, ':'))) { e = SER_EINVAL; goto fail; }
    *c++ = 0;
    memset(&hi, 0, sizeof hi); hi.ai_family = AF_UNSPEC; hi.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(h, c, &hi, &ai) || !ai) { e = SER_EHOST; goto fail; }
#ifdef _WIN32
    if ((fd = socket(ai->ai_family, SOCK_STREAM, 0)) < 0) { e = SER_ERR; goto fail; }
    ioctlsocket(fd, FIONBIO, &nb);
    if (connect(fd, ai->ai_addr, ai->ai_addrlen) < 0) {
        struct pollfd p; socklen_t l = sizeof e;
        if (SER_ERR != WSAEWOULDBLOCK) { e = SER_ERR; goto fail; }
#else
    if ((fd = socket(ai->ai_family, SOCK_STREAM, 0)) < 0) { e = errno; goto fail; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    if (connect(fd, ai->ai_addr, ai->ai_addrlen) < 0) {
        struct pollfd p; socklen_t l = sizeof e;
        if (errno != EINPROGRESS) { e = errno; goto fail; }
#endif
        p.fd = fd; p.events = POLLOUT;
        if (poll(&p, 1, 1000) <= 0) { e = SER_ETIMEDOUT; goto fail; }
        getsockopt(fd, SOL_SOCKET, SO_ERROR, (char *)&e, &l);
        if (e) goto fail;
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
    freeaddrinfo(ai);
    ser_fd = fd; ser_tcp_err = 0;
    snprintf(ser_path, sizeof ser_path, "%s", ser_spec + 4);
    logm("serial: tcp %s connected", ser_path); event("ser tcp %s", ser_path);
    return;
fail:
    if (fd >= 0) sk_close(fd);
    if (ai) freeaddrinfo(ai);
    if (!ser_tcp_err) {                                      /* told once, then tried every 3 s */
        logm("serial: tcp %s: %s", ser_spec + 4, ser_err(e));
        event("note sernodev\t%s\t%s", ser_spec, ser_err(e));
    }
    ser_tcp_err = 1;
}
/* tcp (Windows: a pipe): connected again after a drop */
static void ser_tick(void)
{
    if (ser_tcp && ser_fd < 0 && time(0) - ser_tcp_t >= 3) ser_tcp_connect();
#ifdef _WIN32
    if (ser_pipe && !SER_ON && time(0) - ser_tcp_t >= 3) ser_pipe_open();
#endif
}

/* a tty / a COM port: opened when the server opens the terminal's port */
static void ser_dev_on(void)
{
    if (ser_dev_open() < 0) {
        int e = SER_ERR;
        logm("serial: %s: %s", ser_path, ser_err(e));
        event("note sernodev\t%s\t%s", ser_path, ser_err(e));
    }
}
/* the port of this host behind the terminal's port: SPEC — a path, pty[:LINK], tcp:HOST:PORT or off */
static void ser_switch(const char *spec)
{
#ifndef _WIN32
    if (ser_pty) {                                          /* the old one away */
        if (ser_slave >= 0) close(ser_slave);
        if (ser_link[0]) unlink(ser_link);
        ser_slave = -1; ser_pty = 0; ser_link[0] = 0;
    }
#endif
    ser_shut();
    ser_tcp = 0;
#ifdef _WIN32
    ser_pipe = 0;
#endif
    ser_drop(); ser_path[0] = 0;
    snprintf(ser_spec, sizeof ser_spec, "%s", spec && strcmp(spec, "off") ? spec : "");
    ser_dev = ser_spec[0] ? ser_spec : 0;
    if (!ser_dev) { logm("serial: off"); event("ser off"); return; }
    if (!strncmp(ser_dev, "tcp:", 4)) {                     /* a TCP stream */
        ser_tcp = 1; ser_tcp_err = 0; ser_tcp_connect();
#ifdef _WIN32
    } else if (!strncasecmp(ser_dev, "\\\\.\\pipe\\", 9)) {          /* a named pipe */
        snprintf(ser_path, sizeof ser_path, "%s", ser_dev);
        ser_pipe = 1; ser_tcp_err = 0; ser_pipe_open();
    } else if (!strncmp(ser_dev, "pty", 3) && (!ser_dev[3] || ser_dev[3] == ':')) {
        logm("serial: pty: none on Windows"); event("note sernodev\tpty\t%s", "no pseudo-terminals on Windows");
        ser_dev = 0; return;
#endif
    } else if (strncmp(ser_dev, "pty", 3) || (ser_dev[3] && ser_dev[3] != ':')) {  /* a tty of this host */
        snprintf(ser_path, sizeof ser_path, "%s", ser_dev);
        logm("serial: %s", ser_path); event("ser dev %s", ser_path);
        if (ser_cl >= 0) ser_dev_on();                       /* the server has the port open: at once */
    } else {
#ifndef _WIN32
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
#endif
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
    if (!SER_VIRT && !SER_ON && ser_path[0]) ser_dev_on();   /* off: nothing attached */
}

static void ser_closed(void)
{
    logm("serial: closed by the server");
    ser_cl = -1; ser_rd = 0; ser_na = 0;
    if (ser_qn) { logm("serial: %d bytes not written to the port dropped", ser_qn); ser_qn = 0; }
    if (!SER_VIRT) ser_shut();
    ser_line(0, 0); ser_line(0, 0);
}

/* the queued output to the port as far as it takes it; the answers whose data is written go back */
static void ser_flush_out(void)
{
    int w, i, k;
    while (ser_qn > 0 && SER_ON) {
        if ((w = ser_write(ser_q, ser_qn)) <= 0) {
            if (w < 0 && errno != EAGAIN && errno != EINTR) { logm("serial: write: %s", ser_err(SER_ERR)); ser_drop(); }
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
    if (!SER_ON) ser_drop();                                /* off or no device: nothing attached */
    for (k = 0; k < ser_na && ser_a[k].end <= 0; k++) {
        if (ser_a[k].n == 16 && g16(ser_a[k].m + 10) == 0x0f && SER_ON) {             /* drain */
            if (SER_VIRT) { if (!ser_pty_drained()) break; }
            else ser_drain();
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
            if (SER_VIRT) b = ser_mbits | (SER_ON ? TIOCM_CTS | TIOCM_CAR | TIOCM_DSR : 0);
            else if (SER_ON) b = ser_lines();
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
    if (!SER_ON || (!idle && !ser_rd)) return;
    if ((k = ser_read(d, idle ? (int)sizeof d : ser_rd)) > 0) {
        if (!idle) ser_read_answer(k, d);
        else if (verbose) logm("serial: not open on the server, %d bytes thrown away", k);
    }
    else if ((ser_tcp || SER_PIPE) && (k == 0 || (errno != EAGAIN && errno != EINTR))) {   /* the other end has gone */
        logm("serial: %s%s: closed by the other end, connecting again", ser_tcp ? "tcp " : "", ser_path);
        ser_shut(); ser_tcp_t = time(0); ser_tcp_err = 0;
    }
    else if (k < 0 && errno != EAGAIN && errno != EINTR) logm("serial: read: %s", ser_err(SER_ERR));
}
