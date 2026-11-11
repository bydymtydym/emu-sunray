/*
 * srclient.c — software Sun Ray DTU for SRSS 4.0 (X11 window, keyboard, mouse).
 * Protocol: docs/srss-client/notes.md (reverse engineered). Builds on Linux and Solaris 10:
 *   Linux:      cc -O2 -o srclient srclient.c $(pkg-config --cflags --libs xft) -lX11
 *   Solaris 10: /usr/sfw/bin/gcc -O2 -o srclient srclient.c -I/usr/openwin/include \
 *               -I/usr/sfw/include/freetype2 -L/usr/openwin/lib -R/usr/openwin/lib -lXft -lX11 -lsocket -lnsl
 *               (the window, without srusb: drives and RS-232 — Linux only); without the window
 *               (fixed shortcuts, no menu): cc -O -DNO_UI … -lX11 -lsocket -lnsl
 * Usage: srclient [-g WxH] [-n SN] [-c|-C CARDTYPE.ID [-e]] [-a AUDIOFILE] [-k LAYOUT] [-L] SERVER[,SERVER…]
 *   SERVER,SERVER…: the servers of a failover group — the first one and the alternates (the next
 *   one when the one in use does not answer); a server's redirect to another one is followed.
 *   -n: the terminal's SN ("MAC", 12 hex); by default it is made from this host (or this host and
 *   the terminal network the server is reached by — menu Server; sn_pick), shown in the server's tooltip.
 *   -c: emulated smart card, inserted at start; -C: the same card, not inserted. Insert/remove while
 *   running: Ctrl+Alt+Shift+C (toggle), SIGUSR1 (insert), SIGUSR2 (remove). -e: emulate the card
 *   itself (ATR + APDU, the server reads the ID as from a real card; types — EMU), else the
 *   token TYPE.ID is stated to the server directly; -L: no layout sync (by default the session's
 *   layout, switched with Alt+Shift_L, follows the local XKB group: us = group 0, ru = other).
 *   Ctrl+Alt+Shift+K: the session's layout is the other one (fix after a reconnect).
 *   Ctrl+Alt+Shift+V: type the local clipboard (CLIPBOARD, else PRIMARY) into the session (Latin,
 *   ASCII symbols, Cyrillic via ЙЦУКЕН). From the session: "command | srcopy" or srcopy (its
 *   selection) there — the text comes as pixels (srcopy.c) and goes to the local clipboard; -a: write sound (b1, 48 kHz stereo, signed 16 bit, host byte order;
 *   /dev/audio on Solaris is set up with AUDIO_SETINFO)
 *   Window (srui.c): menu bar and status bar — clipboard, layout, USB drives of this host (srusb),
 *   smart cards (virtual, and the card readers of this host — srpcsc.c, PC/SC), full screen (Ctrl+Alt+Shift+F), resolution; Ctrl+Alt+Shift+M: the menu. -K: kiosk
 *   (full screen at the screen's resolution, no menu). -D SOCKET: debug channel (see dcmd, srctl.py).
 *   The Ctrl+Alt+Shift+… shortcuts above are the defaults: the window changes them (Keyboard ->
 *   Shortcuts…, srclient.conf key.*); built with -DNO_UI — these fixed ones.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <locale.h>
#include <stdarg.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#ifdef _WIN32
#include "srwin.h"                            /* Win32 (srwin.c): Winsock, GDI, waveOut/waveIn */
#else
#include <strings.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/un.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <net/if.h>
#ifdef __sun
#include <sys/sockio.h>
#include <sys/audioio.h>
#endif
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
/* sockets: the same calls as Winsock's in srwin.h */
#define sk_close close
#define sk_read read
#define sk_write write
#define sk_errno errno
#define sk_strerror strerror
#define SK_INPROGRESS EINPROGRESS
#define SK_REFUSED ECONNREFUSED
static void sk_nonblock(int s, int on) { fcntl(s, F_SETFL, on ? fcntl(s, F_GETFL) | O_NONBLOCK : fcntl(s, F_GETFL) & ~O_NONBLOCK); }
#endif

#define FW "4.3_146928-03_2011.10.10.14.05,Boot:MfgPkg_5.01_4.2_2010.03.16.12.44"
#define HW "SunRayP9"

static int W = 1024, H = 768;
static char SN[32];                   /* the terminal's "MAC": -n, else sn_pick */
static int sn_auto = 1;               /* no -n */
static int sn_pernet;                 /* one SN per terminal network (else one for this host) */
static char CARD[128];                /* emulated smart card (-c/-C TYPE.ID): type, id */
static char CARDID[128];
static int card_in;                   /* card inserted (token CARD.CARDID, else pseudo.SN) */
static int tokseq = 1;                /* tokenSeq: +1 on every insert */
static volatile sig_atomic_t card_req; /* from signals: 1 insert, 2 remove */
static int card_emul;                 /* -e: answer the server's APDUs as the card */
/* paste (Ctrl+Alt+Shift+V): the local CLIPBOARD (else PRIMARY) is typed into the session — queue of
   keyboard states (modifiers, HID; 0xff00 = toggle the session layout), sent one per 4 ms */
static int paste_req;                 /* 1: wait for modifiers released, 2: selection requested */
static unsigned short *pq; static int pqn, pqi, pqcap; static double pq_last;
static int card_sel;                  /* emulated card: its file with the number selected */
/* MicroPayflex (Schlumberger; Payflex-All.cfg / MicroPayflex.cfg): ATR history ends with 00a9,
   SELECT FILE 0002, READ RECORD 8 bytes = card ID */
#define PAYFLEX_ATR "atr=3b6900002494010301000100a9 atr.hist_len=09 atr.hs=04"
/* Payflex — the smart card Sun shipped for Sun Ray (370-4328-01; Payflex-All.cfg gives it type Payflex):
   the same SELECT FILE 0002, READ RECORD 8 bytes */
#define SUNRAY_ATR "atr=3b6900002494010201000101a9 atr.hist_len=09 atr.hs=04"
/* ACS ACOS3 (Acos3_16K.cfg, 2011: history of 14 bytes, 410138..., the issuer tag at 7): SELECT
   FILE FF00 (MCU ID), READ RECORD 8 bytes = serial (CLA 80; CLA 00 — 6e00). Newer cards
   have the tag one byte further — the script does not take them; emulated with this ATR */
#define ACOS3_ATR "atr=3bbe11000041013806000c8053574d4c009000 atr.hist_len=0e atr.hs=05"
/* emulated card types: the server's script reads the number — SELECT FILE fid, READ RECORD 8 */
static const struct { const char *type, *atr, *sel, *fid, *rd; } EMU[] = {
    { "MicroPayflex", PAYFLEX_ATR, "00a40000", "0002", "00b20000" },   /* first: the default (emu_of) */
    { "Payflex", SUNRAY_ATR, "00a40000", "0002", "00b20000" },
    { "acos3_16k", ACOS3_ATR, "80a40000", "ff00", "80b20000" },
};
#define NEMU (int)(sizeof EMU / sizeof EMU[0])
static int emu_of(const char *type)    /* the emulation of a card type (others: as MicroPayflex) */
{
    int i;
    for (i = 0; i < NEMU; i++) if (!strcmp(EMU[i].type, type)) return i;
    return 0;
}

static int kbdlayout = 33;           /* -k: keyboard layout, HID country code (33 US, 23 Russia) */
#ifndef _WIN32
static Display *dpy;
static Window top, win;              /* top: the application window (menu, status bar); win: the DTU screen */
static Visual *vis; static int depth;
static GC gc;
static XImage *img;
#endif
static int kiosk;                    /* -K: full screen, no menu and status bar (a terminal of its own) */
static int mock;                     /* -M: the window with made-up things, no network (srui.c) */
static int fullscr;                  /* the window is full screen */
static struct sockaddr_in srv;       /* the server, TCP 7009 */
static char srvname[128];
/* a failover group. SERVER[,SERVER…] on the command line: the first server and the alternates (as
   AuthSrvr and AltAuth of DHCP) — the next one when the one in use does not answer. A server may
   send the DTU to another one of its group (redirectInf: the session of this token is there —
   utswitch -t of Xsetup/Xreset, utswitch -h, utselect), also to one outside the list; when that
   one does not answer: back to the list */
static struct in_addr srvs[8]; static int nsrvs, isrv;
static int srv_changed;              /* another server (redirect, failover): the UI follows (title, srusb) */
static char redir[700];              /* a redirect: its parameters for the next infoReq ("": a plain insert) */
static double trx_t;                 /* 7009: the last line of the server (it answers the keep-alives) */
static char tbuf[8192]; static int tn;
static unsigned char *fbuf;          /* W*H*3 — model of the DTU screen, bytes as sent: B G R */
static int dx0, dy0, dx1, dy1;       /* dirty rectangle */
static int sess_w, sess_h;           /* a session smaller than the screen (started with another resolution) */
static double sess_t;                /* measuring it: the extent of the repaint after connInf, until then */
static int tsock = -1, usock = -1;
static int tconnecting; static double tconn_t;     /* 7009: connect() in progress (non-blocking), since */
/* the OSD code a DTU would show for what went wrong last (SRSS 4.0 Administration Guide, table
   B-1; the window shows it, tools/srss-client/doc/dtu-codes.*.html): 22 — the server refuses the
   connection, 27 — no server answers, 24 — the server dropped it, 6 — access denied; 26 (connected,
   no graphics yet) — srui from act */
static int dtu_fail, dtu_denied;
static double reconnect_t;
/* one "newt" connection per server port: each Xsun session (a new one after card insert or
   logout) and utaudiod talk to the same DTU port, each with its own sequence numbers */
struct conn {
    struct sockaddr_in a;
    unsigned short seq, rnd, ack;
    int npk, npend, resync;
    unsigned int liseq;
    double last, t0;                    /* t0: the first packet of this stream */
    int heard;                          /* the server has echoed our round: it gets our packets */
    unsigned char pend[65536];
};
#define NCONN 8
static struct conn conns[NCONN], *cc, *act;   /* cc: being served, act: gets input (last drawing) */
static int pn;
static struct timeval t0;
static int shiftmask, nkeys;
/* layout sync: the session switches layouts with Alt+Shift_L (GKB and the server's layout script); the client keeps the
   session's assumed layout (0 us, 1 ru) and makes it follow the host XKB group (-L: off) */
static int xkb_ev = -1, lsync = 1, hgroup, sgroup, sync_pend;
/* GKB runs the layout script (xmodmap of the table) a while after the toggle: keys typed before that come
   in the old layout — the paste waits this long after any toggle (its own, the sync's, the user's;
   SR_LAYOUT_WAIT, s) */
static double lay_t, lay_wait = 2.5;
static unsigned char keys[6];
static int buttons, mx, my;
static int nlost;
#ifndef _WIN32
static int fast32;
#endif
static int afd = -1;                          /* sound output: 48 kHz stereo */
static unsigned long aseqn = 0xffffffff;
static int alen;
static double alast;
static short ablk[2 * 16384];
static unsigned char ahave[16384];

static const unsigned char C6[] = {
    0x00,0x78,0x39,'c','o','m','.','s','u','n','.','c','o','r','o','n','a',':','P','1',':',
    'S','u','n','R','a','y','P','9','-','4','.','3','_','1','4','6','9','2','8','-','0','3','_',
    '2','0','1','1','.','1','0','.','1','0','.','1','4','.','0','5',0x1b,0x71,0xd0,0xff,0x00,0x00,
    0x00,0x3a,0,0,0,0,0,0,0,0,0x00,0x0f,0x00,0x20,0x00,0x06,0x00,0x06,0,0,0,0,0,0,0,0,0x00,0x04,
    0x02,0x00,0x00,0x1e,0x00,0x0f,0x00,0x00,0x00,0x80,0x00,0x07,0x00,0x2e,0x00,0x80,0x00,0x03,
    0x00,0x01,0,0,0,0,0,0,0,0 };
static const unsigned char CB[] = { 0x00,0x18,0x00,0x80,0x00,0x06,0x02,0x80,0xff,0xff,0xff,0xff,
    0xdc,0xd6,0x00,0x03,0x00,0x03,0xa2,0x4b };
/* drawing commands we announce (c5): op, parameter as sent by a Sun Ray 3 */
static const unsigned long CAPS[][2] = { {0xa6,0x1e40d5}, {0xa2,0x1cb001}, {0xa5,0x25e00c},
    {0xa3,0x27d00c}, {0xa4,0x27d003}, {0xaa,0x001001}, {0xb9,0x002040}, {0xd2,0x011fff},
    {0xa7,0x2ce069} };                /* a7: video (YUV) — mplayer -vo x11:tsrt */

static void die(const char *m) { perror(m); exit(1); }
#ifndef _WIN32
static int xerror(Display *d, XErrorEvent *e)
{
    char t[128]; XGetErrorText(d, e->error_code, t, sizeof t);
    fprintf(stderr, "X error: %s (request %d)\n", t, e->request_code);
    return 0;
}
#endif
static unsigned int g16(const unsigned char *p) { return p[0] << 8 | p[1]; }
static void p16(unsigned char *p, unsigned int v) { p[0] = v >> 8; p[1] = v; }
static void p32(unsigned char *p, unsigned long v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static int rup(int n, int a) { return (n + a - 1) / a * a; }
static int bmlen(int w, int h) { return rup(rup(w, 8) / 8 * h, 4); }
static double now(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec + t.tv_usec / 1e6; }
static unsigned long ms(void)
{
    struct timeval t; gettimeofday(&t, 0);
    return ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_usec - t0.tv_usec) / 1000) & 0xffffff;
}

/* ---------- framebuffer ---------- */
static void dirty(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    if (dx1 <= dx0) { dx0 = x; dy0 = y; dx1 = x + w; dy1 = y + h; return; }
    if (x < dx0) dx0 = x;
    if (y < dy0) dy0 = y;
    if (x + w > dx1) dx1 = x + w;
    if (y + h > dy1) dy1 = y + h;
}
static void clip(int *x, int *y, int *w, int *h)
{
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > W) *w = W - *x;
    if (*y + *h > H) *h = H - *y;
}
static void pset(int x, int y, const unsigned char *rgb)
{
    unsigned char *p;
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    p = fbuf + (y * W + x) * 3; p[0] = rgb[0]; p[1] = rgb[1]; p[2] = rgb[2];
}
static void fill(int x, int y, int w, int h, const unsigned char *rgb)
{
    int i, j; clip(&x, &y, &w, &h);
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) pset(x + i, y + j, rgb);
    dirty(x, y, w, h);
}
static void bitmap(int x, int y, int w, int h, const unsigned char *bm,
                   const unsigned char *c1, const unsigned char *c0)
{
    int r, c, st = rup(w, 8) / 8;
    for (r = 0; r < h; r++) for (c = 0; c < w; c++) {
        if (bm[r * st + c / 8] >> (7 - c % 8) & 1) pset(x + c, y + r, c1);
        else if (c0) pset(x + c, y + r, c0);
    }
    dirty(x, y, w, h);
}
static void copyarea(int sx, int sy, int x, int y, int w, int h)
{
    int r, n; unsigned char *tmp;
    if (w <= 0 || h <= 0) return;
    tmp = malloc(w * h * 3);
    for (r = 0; r < h; r++) {
        n = w; if (sx + n > W) n = W - sx;
        if (sy + r >= 0 && sy + r < H && n > 0 && sx >= 0) memcpy(tmp + r * w * 3, fbuf + ((sy + r) * W + sx) * 3, n * 3);
    }
    for (r = 0; r < h; r++) {
        n = w; if (x + n > W) n = W - x;
        if (y + r >= 0 && y + r < H && n > 0 && x >= 0) memcpy(fbuf + ((y + r) * W + x) * 3, tmp + r * w * 3, n * 3);
    }
    free(tmp); dirty(x, y, w, h);
}
/* copy from the session (srcopy.c): a window whose pixels (R,G,B) carry "SRC" "LIP", length, sum
   and the bytes, 128 pixels per row; seen here at its top-left corner, read from fbuf when complete */
static int clip_x, clip_y; static double clip_t;
static unsigned char *clip_text; static unsigned long clip_len;
#define CLIP_W 128
static void pixels(int x, int y, int w, int h, const unsigned char *d)
{
    int r, n, st = rup(3 * w, 4);
    if (w >= 2 && d[2] == 'S' && d[1] == 'R' && d[0] == 'C' && d[5] == 'L' && d[4] == 'I' && d[3] == 'P') {
        clip_x = x; clip_y = y; clip_t = now();
    }
    for (r = 0; r < h; r++) {
        n = w; if (x + n > W) n = W - x;
        if (y + r >= 0 && y + r < H && n > 0 && x >= 0) memcpy(fbuf + ((y + r) * W + x) * 3, d + r * st, n * 3);
    }
    dirty(x, y, w, h);
}
static void clip_own(void);                   /* the text (clip_text) -> the local clipboard */
static int clip_byte(unsigned long j)        /* byte j of the image, -1 outside the screen */
{
    unsigned long p = j / 3; int x = clip_x + (int)(p % CLIP_W), y = clip_y + (int)(p / CLIP_W);
    if (x >= W || y >= H) return -1;
    return fbuf[(y * W + x) * 3 + 2 - (int)(j % 3)];   /* fbuf: B G R */
}
static void clip_take(void)                   /* the text of a complete image -> local selections */
{
    unsigned long n, sum = 0, s2, i; unsigned char h[12]; int b;
    for (i = 0; i < 12; i++) { if ((b = clip_byte(i)) < 0) return; h[i] = b; }
    if (memcmp(h, "SRCLIP", 6)) return;
    n = (unsigned long)h[6] << 16 | h[7] << 8 | h[8]; s2 = (unsigned long)h[9] << 16 | h[10] << 8 | h[11];
    if (!n) return;
    free(clip_text); clip_text = malloc(n + 1);
    for (i = 0; i < n; i++) { if ((b = clip_byte(12 + i)) < 0) return; clip_text[i] = b; sum += b; }
    if ((sum & 0xffffff) != s2) return;       /* not all drawn yet */
    clip_text[n] = 0; clip_len = n; clip_t = 0;
    clip_own();
    fprintf(stderr, "copy: %lu bytes from the session to the local clipboard\n", n);
}
#ifndef _WIN32
static void clip_own(void)
{
    XSetSelectionOwner(dpy, XInternAtom(dpy, "CLIPBOARD", False), win, CurrentTime);
    XSetSelectionOwner(dpy, XA_PRIMARY, win, CurrentTime);
}
static void clip_request(XSelectionRequestEvent *r)   /* someone pastes what srcopy sent */
{
    XEvent e; Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False), targets = XInternAtom(dpy, "TARGETS", False);
    memset(&e, 0, sizeof e);
    e.xselection.type = SelectionNotify; e.xselection.requestor = r->requestor;
    e.xselection.selection = r->selection; e.xselection.target = r->target; e.xselection.time = r->time;
    e.xselection.property = r->property ? r->property : r->target;
    if (r->target == targets) {
        Atom t[4]; t[0] = targets; t[1] = utf8; t[2] = XA_STRING; t[3] = XInternAtom(dpy, "TEXT", False);
        XChangeProperty(dpy, r->requestor, e.xselection.property, XA_ATOM, 32, PropModeReplace,
                        (unsigned char *)t, 4);
    } else if (clip_text && (r->target == utf8 || r->target == XA_STRING ||
                             r->target == XInternAtom(dpy, "TEXT", False)))
        XChangeProperty(dpy, r->requestor, e.xselection.property, r->target == XA_STRING ? XA_STRING : utf8,
                        8, PropModeReplace, clip_text, (int)clip_len);
    else e.xselection.property = None;
    XSendEvent(dpy, r->requestor, False, 0, &e);
}
static void cursor(int hx, int hy, int w, int h, const unsigned char *d)
{
    Pixmap src, msk; XColor fg, bg; Cursor cur; int st = rup(w, 8) / 8, i, j;
    if (w <= 0 || h <= 0) {             /* hidden cursor (e.g. at logout) */
        static char z[1];
        src = XCreateBitmapFromData(dpy, win, z, 1, 1); fg.red = fg.green = fg.blue = 0;
        cur = XCreatePixmapCursor(dpy, src, src, &fg, &fg, 0, 0);
        XDefineCursor(dpy, win, cur); XFreePixmap(dpy, src); return;
    }
    char *a = calloc(st * h, 1), *b = calloc(st * h, 1);
    /* Sun bitmaps: MSB first; X bitmaps: LSB first */
    for (j = 0; j < st * h; j++) for (i = 0; i < 8; i++) {
        if (d[8 + j] >> (7 - i) & 1) a[j] |= 1 << i;
        if (d[8 + st * h + j] >> (7 - i) & 1) b[j] |= 1 << i;
    }
    src = XCreateBitmapFromData(dpy, win, a, st * 8, h);
    msk = XCreateBitmapFromData(dpy, win, b, st * 8, h);
    /* colors x B G R: background first, then foreground (newtLoadCursor) */
    bg.red = d[3] << 8; bg.green = d[2] << 8; bg.blue = d[1] << 8;
    fg.red = d[7] << 8; fg.green = d[6] << 8; fg.blue = d[5] << 8;
    cur = XCreatePixmapCursor(dpy, src, msk, &fg, &bg, hx < w ? hx : 0, hy < h ? hy : 0);
    XDefineCursor(dpy, win, cur);
    XFreePixmap(dpy, src); XFreePixmap(dpy, msk); free(a); free(b);
}
static void flush_screen(void)
{
    int x, y, w, h; unsigned char *p;
    if (dx1 <= dx0) return;
    x = dx0; y = dy0; w = dx1 - dx0; h = dy1 - dy0; clip(&x, &y, &w, &h);
    dx0 = dx1 = 0;
    if (w <= 0 || h <= 0) return;
    {
        int i, j;
        if (fast32) {   /* 32 bpp, 0x00RRGGBB, LSB first: bytes B G R x — as in fbuf */
            for (j = y; j < y + h; j++) {
                unsigned char *q = (unsigned char *)img->data + j * img->bytes_per_line + x * 4;
                p = fbuf + (j * W + x) * 3;
                for (i = 0; i < w; i++, p += 3, q += 4) { q[0] = p[0]; q[1] = p[1]; q[2] = p[2]; }
            }
        } else
            for (j = y; j < y + h; j++) for (i = x; i < x + w; i++) {
                p = fbuf + (j * W + i) * 3;
                XPutPixel(img, i, j, (unsigned long)p[2] << 16 | p[1] << 8 | p[0]);
            }
    }
    XPutImage(dpy, win, gc, img, x, y, x, y, w, h);
}
static void img_alloc(void)
{
    if (img) XDestroyImage(img);
    img = XCreateImage(dpy, vis, depth, ZPixmap, 0, calloc(W * H, 4), W, H, 32, 0);
    fast32 = img->bits_per_pixel == 32 && img->byte_order == LSBFirst && img->red_mask == 0xff0000 &&
             img->green_mask == 0xff00 && img->blue_mask == 0xff;
}
#endif

/* ---------- protocol ---------- */
static void tsend(const char *s)
{
    if (tsock < 0 || tconnecting) return;    /* -M; not yet connected: infoReq on connecting tells all */
    if (sk_write(tsock, s, strlen(s)) < 0) {   /* the server has gone (reset): connect again, as on EOF */
        fprintf(stderr, "tcp write: %s: reconnect in 2 s\n", sk_strerror(sk_errno));
        sk_close(tsock); tsock = -1; memset(conns, 0, sizeof conns); cc = act = 0; reconnect_t = now() + 2;
    }
}
static void usend(const unsigned char *payload, int n, int newround)
{
    unsigned char b[2048];
    if (!cc) return;
    cc->seq++; if (newround && !++cc->rnd) cc->rnd = 1;   /* never 0: an echo of 0 is "nothing heard yet" (udp_io) */
    /* [8] bandwidth grant (x 8 KB/s): Xsun reads it with ntohs, libutmedia (mproxy video, utaudio)
       raw on x86 — 0x0100 gave libutmedia 8 KB/s and mproxy broke; 0x0404 reads the same both ways */
    p16(b, cc->seq); p16(b + 2, 0); p16(b + 4, cc->rnd); p16(b + 6, 0x07d0); p16(b + 8, 0x0404);
    p16(b + 10, 0x00ff); p16(b + 12, cc->ack); p16(b + 14, 0x0900);   /* 0x0908 = LZ wanted */
    if (!payload) { b[16] = b[17] = 0; n = 2; } else memcpy(b + 16, payload, n);
    sendto(usock, (char *)b, 16 + n, 0, (struct sockaddr *)&cc->a, sizeof cc->a);
}
static int word(unsigned char *p, int type) { p32(p, (unsigned long)type << 24 | ms()); return 4; }
static double last_kbd;                /* time of the last keyboard report */
static void send_kbd(void)
{
    unsigned char b[16]; int i;
    word(b, 0xc1); p16(b + 4, kbdlayout); p16(b + 6, shiftmask);
    for (i = 0; i < 6; i++) b[8 + i] = i < nkeys ? keys[i] : 0;
    b[14] = b[15] = 0; cc = act; usend(b, 16, 1); last_kbd = now();
}
static void send_mouse(void)
{
    unsigned char b[12];
    word(b, 0xc2); p16(b + 4, 0x40 | buttons); p16(b + 6, mx); p16(b + 8, my); p16(b + 10, 0);
    cc = act; usend(b, 12, 1);
}
static void startup(void)
{
    unsigned char b[512]; int n = 0; unsigned int i;
    usend(0, 0, 0);
    n = word(b, 0xc6); memcpy(b + n, C6, sizeof C6); usend(b, n + sizeof C6, 0);
    n = word(b, 0xc7);
    p16(b + n, 0); p16(b + n + 2, 0); p16(b + n + 4, 0x1400); p16(b + n + 6, 0x0640); n += 8;
    for (i = 0; i < 2; i++) { p16(b + n, 0); p16(b + n + 2, 0); p16(b + n + 4, W); p16(b + n + 6, H); n += 8; }
    usend(b, n, 0);
    n = word(b, 0xc1); p16(b + n, kbdlayout); p16(b + n + 2, shiftmask); memset(b + n + 4, 0, 8); n += 12;
    n += word(b + n, 0xc2); p16(b + n, 0x40 | buttons); p16(b + n + 2, mx); p16(b + n + 4, my);
    p16(b + n + 6, 0); n += 8;
    usend(b, n, 0);
    n = 0;
    for (i = 0; i < sizeof CAPS / sizeof CAPS[0]; i++) {
        n += word(b + n, 0xc5); p32(b + n, CAPS[i][0] << 24 | CAPS[i][1]); n += 4;
    }
    usend(b, n, 1);
}
/* length of command data after the 12-byte header; -1 incomplete; -2 unknown */
static int a7len(const unsigned char *d, int avail);
static int cmdlen(int op, int y, int w, int h, const unsigned char *d, int avail)
{
    switch (op) {
    case 0xb9: case 0xd1: return 0;
    case 0xd8: return 8 * y;
    case 0xa1: return 4 * w * h;
    case 0xa2: case 0xa4: case 0xab: return 4;
    case 0xaa: return avail < 2 ? -1 : d[1] >> 6 == 3 ? 12 : 4;
    case 0xa7: return a7len(d, avail);
    case 0xa8: case 0xac: case 0xb2: return 8;
    case 0xaf: return 12;
    case 0xa3: return 4 + bmlen(w, h);
    case 0xa5: return 8 + bmlen(w, h);
    case 0xa9: return 8 + rup(rup(w, 8) / 8 * h * 2, 4);   /* both bitmaps, padded together */
    case 0xa6: return rup(3 * w, 4) * h;
    case 0xad: return avail < 2 ? -1 : rup((g16(d) & 0xfff) + 2, 4);
    case 0xb1: return rup((w & 0xfff) * ((h >> 12) + 1) * 2, 4);   /* sound */
    }
    return -2;
}
/* video a7 (libutmedia nv_send_frame; mplayer -vo x11:tsrt): x,y,w,h — destination; data:
   src_w u16, src_h u16, 00, flags (dpcm<<6 | subx<<3 | suby; sub 3 means 4), then src_h luma rows
   (dpcm: 4-bit codes, high nibble first, pred = clamp(pred + QT[code]) from 0x80 at each row start,
   (w+1)/2 bytes; else w bytes), then U and V planes ceil(w/subx) x ceil(h/suby) (none if subx 0) */
static const int QT[16] = { -100, -80, -60, -40, -20, -10, -4, -1, 1, 4, 10, 20, 40, 60, 80, 100 };
static int a7sub(int v) { return v == 3 ? 4 : v; }
static int a7len(const unsigned char *d, int avail)
{
    int sw, sh, sx, sy, n;
    if (avail < 6) return -1;
    sw = g16(d); sh = g16(d + 2); sx = a7sub(d[5] >> 3 & 7); sy = a7sub(d[5] & 7);
    n = (d[5] >> 6 & 1 ? (sw + 1) / 2 : sw) * sh;
    if (sx && sy) n += 2 * ((sw + sx - 1) / sx) * ((sh + sy - 1) / sy);
    return rup(n + 6, 4);
}
static int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static void video(int x, int y, int w, int h, const unsigned char *d)
{
    int sw = g16(d), sh = g16(d + 2), dpcm = d[5] >> 6 & 1;
    int sx = a7sub(d[5] >> 3 & 7), sy = a7sub(d[5] & 7), cw, ch, r, c, yb;
    const unsigned char *u, *v; unsigned char *lum;
    if (sw <= 0 || sh <= 0 || w <= 0 || h <= 0) return;
    lum = malloc(sw * sh);
    d += 6;
    for (r = 0; r < sh; r++) {             /* luma */
        unsigned char *o = lum + r * sw;
        if (dpcm) {
            int pred = 0x80;
            for (c = 0; c < sw; c++) {
                int nib = c & 1 ? d[c / 2] & 15 : d[c / 2] >> 4;
                o[c] = pred = clamp255(pred + QT[nib]);
            }
            d += (sw + 1) / 2;
        } else { memcpy(o, d, sw); d += sw; }
    }
    cw = sx ? (sw + sx - 1) / sx : 0; ch = sy ? (sh + sy - 1) / sy : 0;
    u = d; v = d + cw * ch;
    for (r = 0; r < h; r++) {
        int yy = y + r, sr = r * sh / h; unsigned char *p;
        if (yy < 0 || yy >= H) continue;
        for (c = 0; c < w; c++) {
            int xx = x + c, sc = c * sw / w, U = 0, V = 0;
            if (xx < 0 || xx >= W) continue;
            yb = lum[sr * sw + sc] * 1024;
            if (cw) { U = u[sr / sy * cw + sc / sx] - 128; V = v[sr / sy * cw + sc / sx] - 128; }
            p = fbuf + (yy * W + xx) * 3;   /* B G R */
            p[2] = clamp255((yb + 1436 * V) >> 10);
            p[1] = clamp255((yb - 352 * U - 731 * V) >> 10);
            p[0] = clamp255((yb + 1815 * U) >> 10);
        }
    }
    free(lum); dirty(x, y, w, h);
}

/* sound: b1 (iseq as usual) x = aseq<<12 | phase (aseq: block number), y = samples per block - 1, w = nch<<12 | count,
   h = (nch-1)<<12 | interleave-1; data = count*nch 16-bit big-endian samples taken every
   interleave-th position of the block starting at phase (a lost packet thins the block out) */
static void audio_out(void)
{
    int i, j;
    if (afd < 0 || alen <= 0) return;
    for (i = 0; i < alen; i++) if (!ahave[i])      /* hole: repeat the previous sample */
        for (j = 0; j < 2; j++) ablk[i * 2 + j] = i ? ablk[(i - 1) * 2 + j] : 0;
#ifdef _WIN32
    win_audio_write(ablk, alen);
#else
    if (write(afd, (char *)ablk, alen * 4) < 0) { perror("audio write"); close(afd); afd = -1; }
#endif
}
static void audio(const unsigned char *c, const unsigned char *d, int avail)
{
    unsigned long sn = g16(c + 4) >> 12;
    int ph = g16(c + 4) & 0x3f, len = g16(c + 6) + 1, nch = (g16(c + 10) >> 12) + 1;
    int cnt = g16(c + 8) & 0xfff, il = (g16(c + 10) & 0x3f) + 1, k, j, pos;
    if (afd < 0) return;
    if (len > 16384 || nch > 2) return;
    if (cnt > avail / (2 * nch)) cnt = avail / (2 * nch);   /* cut at the packet end */
    if (sn != aseqn) {
        audio_out();
        aseqn = sn; alen = len; memset(ahave, 0, sizeof ahave); alast = now();
    }
    for (k = 0; k < cnt; k++) {
        pos = ph + k * il;
        if (pos >= alen) break;
        for (j = 0; j < 2; j++) ablk[pos * 2 + j] = (short)g16(d + (k * nch + (nch > 1 ? j : 0)) * 2);
        ahave[pos] = 1;
    }
}
/* ---------- microphone (PROTOCOL.md): while a program of the session records (/dev/audio), utaudio
   sends b2 every 2 s: data = IPv4 and UDP port to send the sound to (y 0xffff: stop). The answer:
   c9 with the port the sound comes from (0 on stop). The sound: a packet each 5 ms — a 16-byte header,
   ac, b1 with 240 samples int16 BE mono 48 kHz, as a DTU. The host's sound: SR_MIC (a command writing
   s16 native-endian mono 48 kHz to stdout; default parec), on Solaris /dev/audio; open only while the
   server asks. Off (menu) or no sound: silence, so that the recording program keeps going */
static int mic_on = 1, mic_sk = -1, mic_fd = -1, mic_live, mic_len;
#ifndef _WIN32
static pid_t mic_pid;
#endif
static struct sockaddr_in mic_to;
static unsigned short mic_n;
static double mic_t, mic_t0;                  /* the last b2; the start (silence: paced by the clock) */
static long mic_sent;
#ifndef _WIN32
static unsigned char mic_buf[4096];
#endif
static void ui_mic(int on);
static void mic_send(const unsigned char *pcm)  /* 240 samples, native int16 */
{
    unsigned char b[528]; int i; unsigned is = (unsigned)mic_n * 2;
    p16(b, mic_n); p16(b + 2, 0); p16(b + 4, 1); p16(b + 6, 0); p16(b + 8, 0x00cb); p16(b + 10, 0x0010);
    p16(b + 12, 1); p16(b + 14, 0);
    memset(b + 16, 0, 20); b[16] = 0xac; p16(b + 18, (is + 1) & 0xffff); p32(b + 28, 1); p32(b + 32, is & 0xffff);
    memset(b + 36, 0, 12); b[36] = 0xb1; p16(b + 38, (is + 2) & 0xffff); p16(b + 40, (mic_n & 15) << 12);
    p16(b + 42, 239); p16(b + 44, 1 << 12 | 240);
    for (i = 0; i < 240; i++) { short v; memcpy(&v, pcm + 2 * i, 2); p16(b + 48 + 2 * i, (unsigned short)v); }
    sendto(mic_sk, (char *)b, sizeof b, 0, (struct sockaddr *)&mic_to, sizeof mic_to);
    mic_n++; mic_sent++;
}
static void mic_close_src(void)
{
#ifdef _WIN32
    win_mic_close(); mic_fd = -1;
#else
    if (mic_fd >= 0) { close(mic_fd); mic_fd = -1; }
    if (mic_pid > 0) { kill(mic_pid, SIGTERM); waitpid(mic_pid, 0, 0); mic_pid = 0; }
#endif
    mic_len = 0;
}
static void mic_open_src(void)
{
#ifdef _WIN32
    mic_fd = win_mic_open() ? 1 : -1;        /* waveIn: a flag here, polled (win_mic_poll) */
#elif defined(__sun)
    audio_info_t ai;
    if ((mic_fd = open("/dev/audio", O_RDONLY | O_NONBLOCK)) < 0) { perror("microphone: /dev/audio"); return; }
    AUDIO_INITINFO(&ai);
    ai.record.sample_rate = 48000; ai.record.channels = 1; ai.record.precision = 16;
    ai.record.encoding = AUDIO_ENCODING_LINEAR;
    if (ioctl(mic_fd, AUDIO_SETINFO, &ai) < 0) { perror("microphone: AUDIO_SETINFO"); close(mic_fd); mic_fd = -1; }
#else
    const char *cmd = getenv("SR_MIC"); int pf[2];
    if (!cmd || !*cmd) cmd = "exec parec --raw --format=s16ne --rate=48000 --channels=1 --latency-msec=20";
    if (pipe(pf) < 0) return;
    if ((mic_pid = fork()) == 0) {
        dup2(pf[1], 1); close(pf[0]); close(pf[1]);
        execl("/bin/sh", "sh", "-c", cmd, (char *)0); _exit(127);
    }
    close(pf[1]);
    if (mic_pid < 0) { close(pf[0]); mic_pid = 0; return; }
    mic_fd = pf[0]; fcntl(mic_fd, F_SETFL, O_NONBLOCK);
#endif
}
static void mic_stop(const char *why)
{
    if (!mic_live) return;
    mic_close_src(); mic_live = 0;
    fprintf(stderr, "microphone off (%s): %ld packets\n", why, mic_sent);
    ui_mic(0);
}
static void mic_req(int y, const unsigned char *d)   /* b2 from the server (cc: its stream) */
{
    unsigned char b[8]; struct sockaddr_in a; socklen_t al = sizeof a;
    if (mic_sk < 0) {
        memset(&a, 0, sizeof a); a.sin_family = AF_INET;
        if ((mic_sk = socket(AF_INET, SOCK_DGRAM, 0)) < 0 || bind(mic_sk, (struct sockaddr *)&a, sizeof a) < 0) {
            perror("microphone socket"); if (mic_sk >= 0) close(mic_sk); mic_sk = -1; return;
        }
    }
    if (y == 0xffff) {
        mic_stop("the session stopped recording");
        word(b, 0xc9); p16(b + 4, 0); p16(b + 6, 0); usend(b, 8, 0);
        return;
    }
    memset(&mic_to, 0, sizeof mic_to); mic_to.sin_family = AF_INET;
    memcpy(&mic_to.sin_addr, d, 4); memcpy(&mic_to.sin_port, d + 4, 2);
    mic_t = now();
    if (!mic_live) {
        mic_live = 1; mic_t0 = mic_t; mic_sent = 0;
        if (mic_on) mic_open_src();
        fprintf(stderr, "microphone on: to %s:%u%s\n", inet_ntoa(mic_to.sin_addr), ntohs(mic_to.sin_port),
                !mic_on ? " (off in the menu: silence)" : mic_fd < 0 ? " (no sound source: silence)" : "");
        ui_mic(1);
    }
    getsockname(mic_sk, (struct sockaddr *)&a, &al);
    word(b, 0xc9); memcpy(b + 4, &a.sin_port, 2); p16(b + 6, 0); usend(b, 8, 0);
}
#ifndef _WIN32
static void mic_read(void)
{
    int n = read(mic_fd, mic_buf + mic_len, sizeof mic_buf - mic_len), i;
    if (n <= 0) {
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        fprintf(stderr, "microphone: the sound source has ended: silence\n");
        mic_close_src(); mic_t0 = now(); mic_sent = 0; return;
    }
    mic_len += n;
    for (i = 0; mic_len - i >= 480; i += 480) mic_send(mic_buf + i);
    memmove(mic_buf, mic_buf + i, mic_len - i); mic_len -= i;
}
#endif
static void mic_tick(double t)
{
    static const unsigned char z[480];
    if (!mic_live) return;
    if (t - mic_t > 6) { mic_stop("no request from the server for 6 s"); return; }
    if (mic_fd < 0) while (mic_sent < (long)((t - mic_t0) / 0.005)) mic_send(z);   /* silence */
}
#ifndef NO_UI
static void mic_set(int on)                  /* the menu: pass the host's microphone or silence */
{
    mic_on = on;
    if (!mic_live) return;
    mic_close_src();
    if (on) mic_open_src();
    mic_t0 = now(); mic_sent = 0;
}
#endif
static void packet(const unsigned char *p, int n)
{
    struct conn *k = cc;
    static int lop, lw, lh;
    int i = 0, pad = 0, skip;
    if (n < 16) return;
    if (k->npk && ((g16(p) - k->ack - 1) & 0xffff) >= 0x8000) return;   /* late (reordered) packet */
    if (k->npk && g16(p) != ((k->ack + 1) & 0xffff)) {
        /* lost packets: drop the partial command, resume at the first whole command of this
           packet (header [2] = bytes continuing the previous command), ask for a repaint (c4) */
        fprintf(stderr, "lost packets %u..%u\n", (k->ack + 1) & 0xffff, (g16(p) - 1) & 0xffff);
        nlost++; k->npend = 0; k->resync = 1;
    }
    k->ack = g16(p); k->npk++;
    if (!k->resync && k->npend && !g16(p + 2)) {
        /* nothing continues the pending command: it was cut at the packet end (utaudio b1) */
        if (k->npend >= 12 && k->pend[0] == 0xb1) audio(k->pend, k->pend + 12, k->npend - 12);
        k->npend = 0;
    }
    skip = k->resync ? g16(p + 2) : 0;
    if (16 + skip > n) return;
    if (k->npend + n - 16 - skip > (int)sizeof k->pend) k->npend = 0;
    memcpy(k->pend + k->npend, p + 16 + skip, n - 16 - skip); k->npend += n - 16 - skip;
    while (i + 12 <= k->npend) {
        const unsigned char *c = k->pend + i, *d = c + 12;
        int op = c[0], x = g16(c + 4), y = g16(c + 6), w = g16(c + 8), h = g16(c + 10);
        int len = cmdlen(op, y, w, h, d, k->npend - i - 12);
        if (len == -2) {
            int j;
            fprintf(stderr, "unknown op %02x (packet %d, after %02x %dx%d):", op, k->npk, lop, lw, lh);
            for (j = 0; j < 24 && i + j < k->npend; j++) fprintf(stderr, " %02x", c[j]);
            fprintf(stderr, "\n"); i = k->npend; break;
        }
        if (len == -1 || i + 12 + len > k->npend) break;
        if (k->resync && op != 0xaf) {
            unsigned int is = g16(c + 2);
            if (((is - k->liseq - 1) & 0xffff) != 0 && ((is - k->liseq) & 0xffff) < 0x8000) {
                unsigned char b[16];
                word(b, 0xc4); p32(b + 4, 1); p32(b + 8, (k->liseq + 1) & 0xffff); p32(b + 12, (is - 1) & 0xffff);
                usend(b, 16, 1);
                fprintf(stderr, "repaint requested: iseq %u..%u\n", (k->liseq + 1) & 0xffff, (is - 1) & 0xffff);
            }
            k->resync = 0;
        }
        if (op != 0xaf) k->liseq = g16(c + 2);
        lop = op; lw = w; lh = h;
        if (op >= 0xa2 && op <= 0xa9 && op != 0xa7) act = k;   /* a7: video from a player */
        if (sess_t > 0 && op >= 0xa2 && op <= 0xa7) {
            if (x + w > sess_w) sess_w = x + w > W ? W : x + w;
            if (y + h > sess_h) sess_h = y + h > H ? H : y + h;
        }
        switch (op) {
        case 0xa2: fill(x, y, w, h, d + 1); break;
        case 0xa3: bitmap(x, y, w, h, d + 4, d + 1, 0); break;
        case 0xa5: bitmap(x, y, w, h, d + 8, d + 5, d + 1); break;
        case 0xa4: copyarea(g16(d), g16(d + 2), x, y, w, h); break;
        case 0xa6: pixels(x, y, w, h, d); break;
        case 0xa9: cursor(x, y, w, h, d); break;
        case 0xaf: pad = 1; break;
        case 0xb1: audio(c, d, len); break;
        case 0xb2: mic_req(y, d); break;
        case 0xa7: video(x, y, w, h, d); break;
        }
        i += 12 + len;
    }
    memmove(k->pend, k->pend + i, k->npend - i); k->npend -= i;
    cc = k;
    if (pad || k->npk % 8 == 0) usend(0, 0, 0);
}

#ifndef _WIN32
/* X keysym -> USB HID usage */
static int hidcode(KeySym k)
{
    if (k >= XK_a && k <= XK_z) return 4 + (k - XK_a);
    if (k >= XK_A && k <= XK_Z) return 4 + (k - XK_A);
    if (k >= XK_1 && k <= XK_9) return 0x1e + (k - XK_1);
    if (k >= XK_F1 && k <= XK_F12) return 0x3a + (k - XK_F1);
    switch (k) {
    case XK_0: return 0x27; case XK_Return: return 0x28; case XK_Escape: return 0x29;
    case XK_BackSpace: return 0x2a; case XK_Tab: return 0x2b; case XK_space: return 0x2c;
    case XK_minus: return 0x2d; case XK_equal: return 0x2e; case XK_bracketleft: return 0x2f;
    case XK_bracketright: return 0x30; case XK_backslash: return 0x31; case XK_semicolon: return 0x33;
    case XK_apostrophe: return 0x34; case XK_grave: return 0x35; case XK_comma: return 0x36;
    case XK_period: return 0x37; case XK_slash: return 0x38; case XK_Caps_Lock: return 0x39;
    case XK_Print: return 0x46; case XK_Scroll_Lock: return 0x47; case XK_Pause: return 0x48;
    case XK_Insert: return 0x49; case XK_Home: return 0x4a; case XK_Prior: return 0x4b;
    case XK_Delete: return 0x4c; case XK_End: return 0x4d; case XK_Next: return 0x4e;
    case XK_Right: return 0x4f; case XK_Left: return 0x50; case XK_Down: return 0x51;
    case XK_Up: return 0x52; case XK_Num_Lock: return 0x53; case XK_Menu: return 0x65;
    }
    return 0;
}
static int modbit(KeySym k)
{
    switch (k) {
    case XK_Control_L: case XK_Control_R: return 0x01; case XK_Shift_L: return 0x02;
    case XK_Alt_L: return 0x04; case XK_Meta_L: case XK_Super_L: return 0x08;
    case XK_Shift_R: return 0x20; case XK_ISO_Level3_Shift: case XK_Alt_R: return 0x40;
    case XK_Meta_R: case XK_Super_R: return 0x80;
    }
    return 0;
}
#endif
#if !defined(NO_UI) && !defined(_WIN32)
static void ui_title(void);
#endif
#ifndef _WIN32
static void title(void)
{
    char t[300];
#ifndef NO_UI
    if (top) { ui_title(); return; }          /* the window: srui.c */
#endif
    if (!*CARD) strcpy(t, "Sun Ray");
    else sprintf(t, "Sun Ray - card %s.%s %s (Ctrl+Alt+Shift+C)", CARD, CARDID, card_in ? "IN" : "out");
    XStoreName(dpy, top, t);
}
#endif
static void ui_card_changed(void);
#if !defined(NO_UI) || defined(_WIN32)
static void ui_layout(void);
#endif
static void ui_status_redraw(void);
static void ui_fullscreen(int on);
static void ui_menu_key(void);
#if !defined(NO_UI) && !defined(_WIN32)
static int hk_key(KeySym k, int down);      /* srui.c: the shortcuts (set in the window) */
#endif
/* token events on TCP 7009, as a DTU does (dtu-s1.pcap): remove the current token, insert the new */
/* the window's note on the paste: queued N characters (why 0), cancelled with N left (why: PC_*) */
enum { PC_QUEUED, PC_KEY, PC_CARD, PC_SESSION, PC_CONN };
static void ui_paste(int why, int n);
static void paste_cancel(int why);
static void card(int insert);
#include "srpcsc.c"
/* the card of a reader goes to the server as is (its APDUs to the card): chosen so (menu Cards), or
   no number of it known here (an unknown card: the server may know it); else adapted — emulated */
static int rdr_pass(void) { return card_rdr >= 0 && (!rds[card_rdr].id[0] || rdr_asis); }
/* the server reads the card (ATR + APDU): a card of a reader, or the emulated one (-e) — the ATR
   fields; else 0 (the token TYPE.ID is stated directly). A reader's card with a number known here
   is emulated (the card itself is not touched: programs of this host keep using it): a Payflex —
   with its own ATR, others — as the old card of their type (EMU) */
static const char *card_atr(char *b, int sz)
{
    if (!card_in) return 0;
    if (card_rdr >= 0 && (rdr_pass() || rds[card_rdr].own)) {
        atr_fields(rds[card_rdr].ab, rds[card_rdr].al, b, sz); return b;
    }
    if (card_rdr >= 0 || card_emul) return EMU[emu_of(CARD)].atr;
    return 0;
}
static void card(int insert)
{
    char l[1024], ab[160]; const char *atr;
    if (!*CARD || insert == card_in) return;
    if (insert && rdr_pass() && sc_take(card_rdr) < 0) {
        fprintf(stderr, "card: reader %s: cannot connect to the card\n", rds[card_rdr].name);
        card_rdr = -1; return;
    }
    paste_cancel(PC_CARD);
    /* removal of a card: "type=card id=0", as a DTU sends (dtu-s6.pcap) */
    sprintf(l, "infoReq _=1 event=remove fw=%s hw=%s id=%s namespace=IEEE802 pn=%d sn=%s "
            "state=connected type=%s\n", FW, HW, card_in ? "0" : SN, pn, SN, card_in ? "card" : "pseudo");
    tsend(l);
    if (!insert) sc_drop();
    card_in = insert; tokseq++; card_sel = 0;
    if ((atr = card_atr(ab, sizeof ab)))  /* as a DTU: unknown card, the server reads it */
        sprintf(l, "infoReq MTU=1500 _=1 %s barrierLevel=430 cause=insert ddcconfig=1:0 event=insert "
                "fw=%s hw=%s id=0x0000000000000000 initState=0 namespace=IEEE802 pn=%d sn=%s "
                "startRes=%dx%d:%dx%d state=connected tokenSeq=%d type=Asyncunknown\n",
                atr, FW, HW, pn, SN, W, H, W, H, tokseq);
    else
        sprintf(l, "infoReq MTU=1500 _=1 barrierLevel=430 cause=insert ddcconfig=1:0 event=insert "
                "fw=%s hw=%s id=%s initState=0 namespace=IEEE802 pn=%d sn=%s startRes=%dx%d:%dx%d "
                "state=connected tokenSeq=%d type=%s\n", FW, HW, card_in ? CARDID : SN, pn, SN, W, H,
                W, H, tokseq, card_in ? CARD : "pseudo");
    tsend(l);
    fprintf(stderr, "card %s\n", card_in ? "inserted" : "removed");
    title(); ui_card_changed();
}
#ifndef _WIN32
static void on_signal(int sig) { card_req = sig == SIGUSR1 ? 1 : 2; signal(sig, on_signal); }
#endif
/* another card while one is in: out now, the new one in 2 s later (as a person does; at once the
   server dropped TCP 7009 while it read the new card, 2026-10-23) */
static double card_swap_t;
static char card_swap_tok[120];
static void pq_add(int mods, int hid)
{
    if (pqn + 2 > pqcap) { pqcap = pqcap ? pqcap * 2 : 1024; pq = realloc(pq, pqcap * sizeof *pq); }
    pq[pqn++] = mods << 8 | hid;
}
/* character -> US key (HID, shift) */
static int us_key(unsigned c, int *sh)
{
    /* sym, ssym and symhid go in step (backslash and bar twice: one key) */
    static const char *sym = "-=[]\\\\;'`,./", *ssym = "_+{}||:\"~<>?";
    static const unsigned char symhid[] = { 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x31, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38 };
    static const char *sdig = ")!@#$%^&*(";
    const char *p;
    *sh = 0;
    if (c > 127) return 0;                           /* strchr below takes a byte: U+0440 would be '@' */
    if (c >= 'a' && c <= 'z') return 4 + c - 'a';
    if (c >= 'A' && c <= 'Z') { *sh = 1; return 4 + c - 'A'; }
    if (c >= '1' && c <= '9') return 0x1e + c - '1';
    if (c == '0') return 0x27;
    if (c == '\n' || c == '\r') return 0x28;
    if (c == '\t') return 0x2b;
    if (c == ' ') return 0x2c;
    if (c && (p = strchr(sdig, c))) { *sh = 1; return p == sdig ? 0x27 : 0x1e + (p - sdig) - 1; }
    if (c && (p = strchr(sym, c))) return symhid[p - sym];
    if (c && (p = strchr(ssym, c))) { *sh = 1; return symhid[p - ssym]; }
    return 0;
}
/* Cyrillic (U+0401..U+0451) -> US key of the ЙЦУКЕН layout (the server's ru table), shift for capitals */
static int ru_key(unsigned c, int *sh)
{
    static const char *lat = "f,dult;pbqrkvyjghcnea[wxio]sm'.z";   /* а..я */
    unsigned l = c; int s2;
    *sh = 0;
    if (c == 0x401) { *sh = 1; return 0x35; }       /* Ё */
    if (c == 0x451) return 0x35;                     /* ё */
    if (c >= 0x410 && c <= 0x42f) { *sh = 1; l = c + 0x20; }
    if (l < 0x430 || l > 0x44f) return 0;
    return us_key((unsigned char)lat[l - 0x430], &s2);
}
static int pq_chars(int from)              /* characters queued from entry FROM (a key down each) */
{
    int i, n = 0;
    for (i = from; i < pqn; i++) n += pq[i] != 0xff00 && (pq[i] & 0xff);
    return n;
}
static void paste_text(const unsigned char *t, int n)
{
    int i = 0, lay = sgroup, k, sh;
    pqn = pqi = 0;
    while (i < n) {
        unsigned c = t[i++];
        if (c >= 0xc0 && i < n) {                     /* UTF-8, 2 or 3 bytes */
            if (c < 0xe0) { c = (c & 0x1f) << 6 | (t[i++] & 0x3f); }
            else if (i + 1 < n) { c = (c & 0x0f) << 12 | (t[i] & 0x3f) << 6 | (t[i + 1] & 0x3f); i += 2; }
        }
        if (c == '\r' && i < n && t[i] == '\n') continue;
        /* the same in both layouts (the server's ru table keeps them): no switch for these */
        if ((k = us_key(c, &sh))) { if (lay != 0 && !strchr("\n\t 0123456789-=!%*()_+", (int)c)) { pq_add(0xff, 0); lay = 0; } }
        else if ((k = ru_key(c, &sh))) { if (lay != 1) { pq_add(0xff, 0); lay = 1; } }
        else continue;                               /* not typeable */
        pq_add(sh ? 0x02 : 0, k); pq_add(0, 0);
    }
    fprintf(stderr, "paste: %d characters queued\n", pq_chars(0));
    if (pqn) ui_paste(PC_QUEUED, pq_chars(0));
}
static void sync_layout(void);
/* the paste stops: a key of the user, the card out or in, another session, the connection lost —
   the rest is not typed into what is there now (a login window, another user's session) */
static void paste_cancel(int why)
{
    int left = pq_chars(pqi);
    if (pqi >= pqn) return;
    fprintf(stderr, "paste cancelled (%s): %d characters not typed\n",
            why == PC_KEY ? "a key" : why == PC_CARD ? "card" : why == PC_SESSION ? "another session" : "connection lost", left);
    pqn = pqi = 0; nkeys = 0; shiftmask = 0;
    if (act) send_kbd();
    ui_paste(why, left);
}
static void pq_step(void)
{
    double t = now(); unsigned short v;
    if (pqi >= pqn || t - pq_last < 0.004 || t - lay_t < lay_wait || !act) return;
    v = pq[pqi++]; pq_last = t;
    if (v == 0xff00) {                                /* toggle the session layout (Alt+Shift_L) */
        shiftmask = 0x04; nkeys = 0; send_kbd(); shiftmask = 0x06; send_kbd();
        shiftmask = 0x04; send_kbd(); shiftmask = 0; send_kbd(); sgroup = !sgroup; lay_t = t;
        return;
    }
    shiftmask = v >> 8; nkeys = (v & 0xff) != 0; keys[0] = v & 0xff; send_kbd();
    if (pqi >= pqn) { pqn = pqi = 0; nkeys = 0; shiftmask = 0; sync_layout(); }
}
static void sync_layout(void)
{
    if (!lsync || xkb_ev < 0 || !act || (hgroup ? 1 : 0) == sgroup) { sync_pend = 0; return; }
    /* GKB grabs exactly Alt+Shift_L: wait until the user's keys are released */
    if (shiftmask || nkeys || pqi < pqn) { sync_pend = 1; return; }
    sync_pend = 0;
    shiftmask = 0x04; send_kbd();                /* Alt_L, Shift_L down, up: GKB toggles */
    shiftmask = 0x06; send_kbd();
    shiftmask = 0x04; send_kbd();
    shiftmask = 0; send_kbd();
    sgroup = !sgroup; lay_t = now();
    fprintf(stderr, "layout sync: session -> %s\n", sgroup ? "ru" : "us");
}
#ifndef _WIN32
static void key(XKeyEvent *e, int down)
{
    /* first (Latin) group: the key, not the local layout — layouts are switched in the session */
    KeySym k = XkbKeycodeToKeysym(dpy, e->keycode, 0, 0); int m = modbit(k), c, i;
    if (getenv("SR_DEBUG")) fprintf(stderr, "key %s %s mods %02x\n", XKeysymToString(k), down ? "down" : "up", shiftmask);
    if (pqi < pqn) {                          /* pasting: a key (Esc) stops it and is not sent */
        if (down && !m) paste_cancel(PC_KEY);
        return;
    }
    if (m) {
        /* the session's switch: Shift_L pressed while only Alt is held (GKB grabs exactly
           Alt+Shift_L: with Ctrl too it does not switch) */
        if (down && m == 0x02 && (shiftmask & 0xff) == 0x04) { sgroup = !sgroup; lay_t = now(); }
        if (down) shiftmask |= m; else shiftmask &= ~m;
        send_kbd(); return;
    }
#ifndef NO_UI
    if (hk_key(k, down)) return;             /* the window's shortcuts (Keyboard -> Shortcuts…) */
#else
    if (k == XK_k && (shiftmask & 0x01) && (shiftmask & 0x44) && (shiftmask & 0x22)) {
        /* Ctrl+Alt+Shift+K: the session's layout is not the assumed one (reconnect to a session
           left in ru): flip the assumption, then make the session follow the local layout */
        if (down) { sgroup = !sgroup; sync_layout(); }
        return;
    }
    if (k == XK_v && (shiftmask & 0x01) && (shiftmask & 0x44) && (shiftmask & 0x22)) {
        if (down) paste_req = 1;          /* Ctrl+Alt+Shift+V: paste, once the keys are released */
        return;
    }
    if (k == XK_c && (shiftmask & 0x01) && (shiftmask & 0x44) && (shiftmask & 0x22)) {
        if (down) card(!card_in);         /* Ctrl+Alt+Shift+C: card in/out, not sent */
        return;
    }
    if ((k == XK_f || k == XK_m) && (shiftmask & 0x01) && (shiftmask & 0x44) && (shiftmask & 0x22)) {
        /* Ctrl+Alt+Shift+F: full screen on/off; +M: the menu at the pointer (also in full screen) */
        if (down && !kiosk) { if (k == XK_f) ui_fullscreen(!fullscr); else ui_menu_key(); }
        return;
    }
#endif
    if (!(c = hidcode(k))) return;
    for (i = 0; i < nkeys && keys[i] != c; i++) ;
    if (down && i == nkeys && nkeys < 6) keys[nkeys++] = c;
    if (!down && i < nkeys) { memmove(keys + i, keys + i + 1, nkeys - i - 1); nkeys--; }
    send_kbd();
}
#endif

/* the DTU screen W x H: frame buffer and image */
static void screen_alloc(void)
{
    free(fbuf); fbuf = calloc(W * H, 3);
    img_alloc();                              /* the image of the platform (XImage, DIB section) */
}
/* -M: the screen — SR_MOCK_SCREEN (PPM, P6) or a gradient */
static void mock_screen(void)
{
    FILE *f = getenv("SR_MOCK_SCREEN") ? fopen(getenv("SR_MOCK_SCREEN"), "rb") : 0; int x, y, w = 0, h = 0, mx = 0;
    if (f && fscanf(f, "P6 %d %d %d", &w, &h, &mx) == 3 && fgetc(f) != EOF)
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            int r = fgetc(f), g = fgetc(f), b = fgetc(f);
            if (x < W && y < H) { unsigned char *p = fbuf + (y * W + x) * 3; p[0] = b; p[1] = g; p[2] = r; }
        }
    else for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
        unsigned char *p = fbuf + (y * W + x) * 3; p[0] = 120 + y * 60 / H; p[1] = 80 + y * 40 / H; p[2] = 50 + x * 20 / W;
    }
    if (f) fclose(f);
    dirty(0, 0, W, H); flush_screen();
}
/* TCP 7009: (re)connect as a DTU after power on — the server gives the session again. A failed
   connection is tried again every 3 s (reconnect_t), as a DTU does. connect() does not block the
   window: in progress (tconnecting) until the socket is writable (connect_done) or 10 s (connect_check) */
static char srvarg[128];             /* the server as given: a name not resolved yet - again on each try */
#if defined(NO_UI) && !defined(_WIN32)
static int sv_other(struct in_addr cur, struct in_addr *out) { (void)cur; (void)out; return 0; }   /* the window hears the announcements */
#else
static int sv_other(struct in_addr cur, struct in_addr *out);     /* srsv.c */
#endif
/* the server in use does not answer: the next one of the list (after a redirect: back to the list).
   One server given: another one that announces itself in its network — a DTU finds it by broadcast
   (AltAuth of DHCP ends with 255.255.255.255); when that one fails, the given one is tried again */
static void next_server(void)
{
    struct in_addr a;
    if (!nsrvs) return;                       /* a name not resolved yet */
    if (srv.sin_addr.s_addr == srvs[isrv].s_addr && srv.sin_port == htons(7009)) {
        if (nsrvs > 1) { isrv = (isrv + 1) % nsrvs; a = srvs[isrv]; }
        else if (!sv_other(srvs[0], &a)) return;
    } else a = srvs[isrv];
    srv.sin_addr = a; srv.sin_port = htons(7009);
    snprintf(srvname, sizeof srvname, "%s", inet_ntoa(srv.sin_addr));
    redir[0] = 0; srv_changed = 1;
    fprintf(stderr, "next server: %s\n", srvname);
    title();
}
static void connect_fail(const char *why, int code)
{
    dtu_fail = code;
    fprintf(stderr, "connect %s:%d: %s, again in 3 s\n", srvname, ntohs(srv.sin_port), why);
    if (tsock >= 0) sk_close(tsock);
    tsock = -1; tconnecting = 0; reconnect_t = now() + 3;
    next_server();
}
static void connect_done(void)
{
    char line[2048], ab[160], fs[32] = ""; const char *atr; int e = 0; socklen_t el = sizeof e;
    if (getsockopt(tsock, SOL_SOCKET, SO_ERROR, (char *)&e, &el) < 0) e = sk_errno;
    if (e) { connect_fail(sk_strerror(e), e == SK_REFUSED ? 22 : 27); return; }
    tconnecting = 0; dtu_fail = 0; trx_t = now();
    sk_nonblock(tsock, 0);
    atr = card_atr(ab, sizeof ab);
    /* firstServer: the server of the list this DTU went to first (a DTU tells it to every server);
       after a redirect — cause=redirect and what the redirecting server said (redirect) */
    if (nsrvs) snprintf(fs, sizeof fs, " firstServer=%08x", (unsigned)ntohl(srvs[isrv].s_addr));
    sprintf(line, "infoReq MTU=1500 _=1 %s%sbarrierLevel=430 cause=%s ddcconfig=1:0 event=insert "
            "id=%s initState=1 pn=%d startRes=%dx%d:%dx%d state=disconnected tokenSeq=1 type=%s "
            "fw=%s hw=%s namespace=IEEE802 sn=%s%s%s\n", atr ? atr : "", atr ? " " : "",
            redir[0] ? "redirect" : "insert",
            !card_in ? SN : atr ? "0x0000000000000000" : CARDID, pn, W, H, W, H,
            !card_in ? "pseudo" : atr ? "Asyncunknown" : CARD, FW, HW, SN, fs, redir);
    redir[0] = 0;
    tsend(line);
}
/* one SN, one client on this host: two with the same SN take the terminal from each other on the
   server without end (each connection drops the other's) and their srusb fight for the port */
static int sn_busy;
#ifndef _WIN32
static int sn_fd = -1;
#endif
static int sn_lock(void)
{
#ifdef _WIN32
    return win_sn_lock();                     /* a named mutex per SN */
#else
    char p[256]; const char *d = getenv("XDG_RUNTIME_DIR"); int fd;
    if (sn_fd >= 0) { close(sn_fd); sn_fd = -1; }                     /* the SN before (another network) */
    if (d && *d) snprintf(p, sizeof p, "%s/srclient-%s.lock", d, SN);
    else snprintf(p, sizeof p, "/tmp/srclient-%s-%d.lock", SN, (int)getuid());
    if ((fd = open(p, O_RDWR | O_CREAT, 0600)) < 0) return 0;          /* cannot tell: go on */
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (lockf(fd, F_TLOCK, 0) < 0) { close(fd); return -1; }   /* POSIX: Solaris 10 has no flock */
    sn_fd = fd; return 0;                                              /* held while running */
#endif
}
/* the SN without -n: 08:00:20 (Sun) + 3 bytes of FNV-1a of "HOSTNAME" — one for this host (the
   default), or of "HOSTNAME NETWORK/PREFIX" (sn_pernet, menu Server) — the network of this host's
   address towards the server (the mask of its interface): a terminal network sees one SN of this
   host (all its servers), another network — another one. The same after a restart. Made at each
   connection to the server; another one (the server elsewhere, the mode changed): sn_changed —
   srusb starts again with it (srui.c) */
static int sn_changed;
static void sn_pick(void)
{
    char key[400], sn[16]; const char *p; unsigned h = 2166136261U;
    if (!sn_auto || mock) return;
    gethostname(key, 256); key[255] = 0;
#ifdef _WIN32
    if (sn_pernet) win_netkey(key, sizeof key, &srv);   /* " NETWORK/PREFIX" (GetAdaptersAddresses) */
#else
    if (sn_pernet) {
        struct sockaddr_in l; socklen_t ll = sizeof l; struct ifconf ic; struct ifreq ifr[64];
        unsigned long m = 0xffffffffUL, net; int s, i, pre;
        if ((s = socket(AF_INET, SOCK_DGRAM, 0)) < 0) return;
        memset(&l, 0, sizeof l);
        if (connect(s, (struct sockaddr *)&srv, sizeof srv) < 0 || getsockname(s, (struct sockaddr *)&l, &ll) < 0) {
            close(s); return;                     /* no route yet: the next connection */
        }
        ic.ifc_len = sizeof ifr; ic.ifc_req = ifr;
        if (ioctl(s, SIOCGIFCONF, &ic) == 0)
            for (i = 0; i < ic.ifc_len / (int)sizeof ifr[0]; i++)
                if (((struct sockaddr_in *)&ifr[i].ifr_addr)->sin_addr.s_addr == l.sin_addr.s_addr &&
                    ioctl(s, SIOCGIFNETMASK, &ifr[i]) == 0) {
                    m = ntohl(((struct sockaddr_in *)&ifr[i].ifr_addr)->sin_addr.s_addr); break;
                }
        close(s);
        for (pre = 0; pre < 32 && m & 0x80000000UL >> pre; pre++) ;
        net = ntohl(l.sin_addr.s_addr) & m;
        snprintf(key + strlen(key), sizeof key - strlen(key), " %lu.%lu.%lu.%lu/%d",
                 net >> 24 & 255, net >> 16 & 255, net >> 8 & 255, net & 255, pre);
    }
#endif
    for (p = key; *p; p++) { h ^= (unsigned char)*p; h *= 16777619U; }
    snprintf(sn, sizeof sn, "080020%06x", h & 0xffffff);
    if (!strcmp(sn, SN)) return;
    fprintf(stderr, "terminal %s (%s)\n", sn, key);
    strcpy(SN, sn); sn_changed = 1;
    sn_busy = sn_lock() < 0;
}
static void connect_7009(void)
{
    if (tsock >= 0) sk_close(tsock);
    tsock = -1; tn = 0; tokseq = 1; reconnect_t = 0; tconnecting = 0;
    if (srvarg[0]) {                          /* a name: the resolver may answer now */
        struct hostent *he = gethostbyname(srvarg);
        if (!he) { connect_fail("unknown host", 27); return; }
        memcpy(&srv.sin_addr, he->h_addr, 4); srvarg[0] = 0;
        snprintf(srvname, sizeof srvname, "%s", inet_ntoa(srv.sin_addr));
        srvs[0] = srv.sin_addr; nsrvs = 1; isrv = 0;
        title();
    }
    sn_pick();
    if (sn_busy) return;
    if (!SN[0]) { connect_fail("no route", 27); return; }
    if ((tsock = socket(AF_INET, SOCK_STREAM, 0)) < 0) die("socket");
    sk_nonblock(tsock, 1);
    if (connect(tsock, (struct sockaddr *)&srv, sizeof srv) < 0) {
        int e = sk_errno;
        if (e != SK_INPROGRESS) { connect_fail(sk_strerror(e), e == SK_REFUSED ? 22 : 27); return; }
        tconnecting = 1; tconn_t = now(); return;
    }
    connect_done();
}
#if !defined(NO_UI) || defined(_WIN32)
/* another screen resolution: the DTU "restarts" with a monitor of W x H */
static void set_resolution(int w, int h)
{
    if (w == W && h == H) return;
    fprintf(stderr, "resolution %dx%d -> %dx%d: reconnect\n", W, H, w, h);
    W = w; H = h; screen_alloc(); sess_w = sess_h = 0;
    memset(conns, 0, sizeof conns); cc = act = 0;
    ui_layout();
    if (mock) { mock_screen(); return; }
    connect_7009();
    ui_status_redraw();
}
#endif

#ifdef _WIN32
#include "srwin.c"
#elif !defined(NO_UI)
#include "srui.c"
#else
static void ui_init(int argc, char **argv)
{
    XSetWindowAttributes wa;
    wa.background_pixel = BlackPixel(dpy, DefaultScreen(dpy));
    wa.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | FocusChangeMask | StructureNotifyMask;
    top = XCreateWindow(dpy, DefaultRootWindow(dpy), 0, 0, W, H, 0, depth, InputOutput, vis,
                        CWBackPixel | CWEventMask, &wa);
    wa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    win = XCreateWindow(dpy, top, 0, 0, W, H, 0, depth, InputOutput, vis, CWBackPixel | CWEventMask, &wa);
    title(); gc = XCreateGC(dpy, win, 0, 0);
    XMapWindow(dpy, win); XMapWindow(dpy, top); XFlush(dpy);
}
static void ui_fullscreen(int on) { (void)on; }
static void ui_menu_key(void) { }
static void ui_card_changed(void) { }
/* a card put into a reader: into the session, if none is there (the window: srui.c) */
static void rdr_inserted(int r)
{
    if (card_in || !rdr_auto) return;
    card_rdr = r;
    snprintf(CARD, sizeof CARD, "%s", rds[r].type[0] ? rds[r].type : "Asyncunknown");
    snprintf(CARDID, sizeof CARDID, "%s", rds[r].id[0] ? rds[r].id : "0");
    card(1);
}
static void rdr_removed(int r) { if (card_in && card_rdr == r) card(0); }
static void ui_status_redraw(void) { }
static int ui_event(XEvent *e) { (void)e; return 0; }
static void ui_fds(fd_set *rf, int *mx) { (void)rf; (void)mx; }
static void ui_io(fd_set *rf) { (void)rf; }
static void ui_tick(double t) { (void)t; }
static void ui_session_size(void) { }
static void ui_paste(int why, int n) { (void)why; (void)n; }
static void ui_mic(int on) { (void)on; }
#endif

/* ---------- debug channel (-D PATH): a Unix socket, one command per line, answer "ok ..." / "err ..."
   (tools: srctl.py). Input goes to the session as from the window, timed like a person:
     type TEXT          — typed (as the paste: Latin, Cyrillic via the session layout), in its turn:
                          the commands after it wait until it is typed
     key SPEC...        — keys one after another; SPEC: [ctrl+][shift+][alt+][meta+]KEYSYM (Return,
                          F1, a, Delete ...), e.g. key ctrl+alt+Delete
     move X Y | click X Y [BUTTON] | dclick X Y | down BUTTON | up BUTTON   — DTU screen coordinates
     shot FILE          — the DTU screen (frame buffer) as PPM; state — resolution, session size, card,
                          connections
     card in TYPE.ID | card out | card reader N (the card of reader N);  readers — the card readers;
     res WxH;  full 0|1;  usb pass|release SYS;  quit */
static int dsock = -1, dcl = -1, dn;
static char dbuf[4096];
struct dq { double t; int type, a, b; char *s; };   /* queued input: 0 mouse move a,b; 1 buttons a; 2 keyboard
                                                     a=mods b=hid; 3 paste S (the rest waits until typed) */
static struct dq dqs[512]; static int ndq;
static double dq_tail;
static void dq_add(double delay, int type, int a, int b)
{
    double t = now();
    if (dq_tail < t) dq_tail = t;
    dq_tail += delay;
    if (ndq < 512) { dqs[ndq].t = dq_tail; dqs[ndq].type = type; dqs[ndq].a = a; dqs[ndq].b = b; dqs[ndq++].s = 0; }
}
static void dq_step(void)
{
    static double wt; double t = now(); int i;
    if (pqi < pqn) {                         /* a paste typing: the rest after it, keeping its delays */
        if (wt) for (i = 0; i < ndq; i++) dqs[i].t += t - wt;
        if (ndq && dq_tail < dqs[ndq - 1].t) dq_tail = dqs[ndq - 1].t;
        wt = t; return;
    }
    wt = 0;
    while (ndq && dqs[0].t <= t && act && pqi >= pqn) {
        struct dq q = dqs[0];
        memmove(dqs, dqs + 1, --ndq * sizeof *dqs);
        if (q.type == 3) { if (q.s) paste_text((const unsigned char *)q.s, strlen(q.s)); free(q.s); wt = t; }
        else if (q.type == 0) { mx = q.a; my = q.b; send_mouse(); }
        else if (q.type == 1) { buttons = q.a; send_mouse(); }
        else { shiftmask = q.a; nkeys = q.b != 0; keys[0] = q.b; send_kbd(); }
    }
}
static void dreply(const char *f, ...)
{
    char b[4000]; va_list ap; int n;
    va_start(ap, f); n = vsnprintf(b, sizeof b - 1, f, ap); va_end(ap);
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    if (dcl >= 0 && sk_write(dcl, b, n) < 0) { sk_close(dcl); dcl = -1; }
}
static int dkey(const char *spec)
{
    char b[64], *p, *q; int mods = 0, hid;
#ifndef _WIN32
    KeySym k;
#endif
    snprintf(b, sizeof b, "%s", spec);
    for (p = b; (q = strchr(p, '+')) && q[1]; p = q + 1) {
        *q = 0;
        if (!strcasecmp(p, "ctrl")) mods |= 0x01;
        else if (!strcasecmp(p, "shift")) mods |= 0x02;
        else if (!strcasecmp(p, "alt")) mods |= 0x04;
        else if (!strcasecmp(p, "meta")) mods |= 0x08;
        else if (!strcasecmp(p, "altgr")) mods |= 0x40;
        else return -1;
    }
#ifdef _WIN32
    if (!(hid = win_key_name(p, &mods))) return -1;   /* the X keysym names (srwin.c) */
#else
    if ((k = XStringToKeysym(p)) == NoSymbol || !(hid = hidcode(k))) return -1;
    if (k >= XK_A && k <= XK_Z) mods |= 0x02;
#endif
    if (mods) dq_add(0.03, 2, mods, 0);
    dq_add(0.03, 2, mods, hid);
    dq_add(0.08, 2, mods, 0);
    if (mods) dq_add(0.03, 2, 0, 0);
    return 0;
}
static void dshot(const char *f)
{
    FILE *o = fopen(f, "wb"); int i;
    if (!o) { dreply("err %s: %s", f, strerror(errno)); return; }
    fprintf(o, "P6\n%d %d\n255\n", W, H);
    for (i = 0; i < W * H; i++) { putc(fbuf[3 * i + 2], o); putc(fbuf[3 * i + 1], o); putc(fbuf[3 * i], o); }
    fclose(o);
    dreply("ok %dx%d", W, H);
}
static void dcmd(char *l)
{
    char c[16], a1[300] = "", *rest; int n = 0, x, y, b;
    if (sscanf(l, "%15s %n", c, &n) < 1) return;
    rest = l + n;
    sscanf(rest, "%299s", a1);
    if (!strcmp(c, "type")) {                 /* in the order with key, click…: queued, typed in its turn */
        int n0 = ndq;
        dq_add(0, 3, 0, 0);
        if (ndq > n0) dqs[ndq - 1].s = strdup(rest);
        dreply("ok");
    }
    else if (!strcmp(c, "key")) {
        char *t;
        for (t = strtok(rest, " "); t; t = strtok(0, " ")) if (dkey(t)) { dreply("err key %s", t); return; }
        dreply("ok");
    } else if (!strcmp(c, "move") && sscanf(rest, "%d %d", &x, &y) == 2) { dq_add(0, 0, x, y); dreply("ok"); }
    else if ((!strcmp(c, "click") || !strcmp(c, "dclick")) && sscanf(rest, "%d %d", &x, &y) == 2) {
        int bit; b = 1; sscanf(rest, "%*d %*d %d", &b);
        bit = b == 2 ? 2 : b == 3 ? 4 : 1;
        dq_add(0, 0, x, y); dq_add(0.1, 1, buttons | bit, 0); dq_add(0.1, 1, buttons & ~bit, 0);
        if (c[0] == 'd') { dq_add(0.1, 1, buttons | bit, 0); dq_add(0.1, 1, buttons & ~bit, 0); }
        dreply("ok");
    } else if ((!strcmp(c, "down") || !strcmp(c, "up")) && sscanf(rest, "%d", &b) == 1) {
        int bit = b == 2 ? 2 : b == 3 ? 4 : 1;
        dq_add(0.05, 1, c[0] == 'd' ? buttons | bit : buttons & ~bit, 0); dreply("ok");
    } else if (!strcmp(c, "shot") && a1[0]) dshot(a1);
    else if (!strcmp(c, "state"))
        dreply("ok res=%dx%d session=%dx%d server=%s sn=%s card=%s%s%s%s conn=%d queue=%d", W, H,
               sess_w ? sess_w : W, sess_w ? sess_h : H, srvname, SN, card_in ? "in:" : "out",
               card_in ? CARD : "", card_in ? "." : "", card_in ? CARDID : "", act != 0, ndq + pqn - pqi);
    else if (!strcmp(c, "card") && !strcmp(a1, "out")) { card(0); dreply("ok"); }
    else if (!strcmp(c, "card") && !strncmp(a1, "in", 2)) {
        char tok[200] = "", *dot; sscanf(rest, "%*s %199s", tok);
        if (!(dot = strchr(tok, '.'))) { dreply("err card in TYPE.ID"); return; }
        card_rdr = -1;
        if (card_in) {                         /* another card: out now, in 2 s later */
            card(0); snprintf(card_swap_tok, sizeof card_swap_tok, "%s", tok); card_swap_t = now() + 2;
            dreply("ok swap"); return;
        }
        *dot = 0; snprintf(CARD, sizeof CARD, "%s", tok); snprintf(CARDID, sizeof CARDID, "%s", dot + 1);
        card(1); dreply("ok");
    }
    else if (!strcmp(c, "card") && !strcmp(a1, "reader") && sscanf(rest, "%*s %d", &x) == 1) {
        if (x < 0 || x >= nrd || !rds[x].present) { dreply("err no card in reader %d", x); return; }
        if (card_in) card(0);
        card_rdr = x;
        snprintf(CARD, sizeof CARD, "%s", rds[x].type[0] ? rds[x].type : "Asyncunknown");
        snprintf(CARDID, sizeof CARDID, "%s", rds[x].id[0] ? rds[x].id : "0");
        card(1); dreply(card_in ? "ok" : "err cannot connect to the card");
    } else if (!strcmp(c, "readers")) {
        char o[1200]; int k = 0, i;
        for (i = 0; i < nrd && k < (int)sizeof o - 300; i++)
            k += snprintf(o + k, sizeof o - k, " [%d|%s|%s|%s%s%s|%s]", i, rds[i].name, rds[i].present ? "in" : "empty",
                          rds[i].type, rds[i].id[0] ? "." : "", rds[i].id, rds[i].atr);
        dreply("ok %d%s", nrd, o);
    }
#if !defined(NO_UI) || defined(_WIN32)
    else if (!strcmp(c, "res") && sscanf(rest, "%dx%d", &x, &y) == 2) { res_choose(x, y); dreply("ok"); }
    else if (!strcmp(c, "full")) { ui_fullscreen(atoi(a1)); dreply("ok"); }
#endif
#if !defined(NO_UI)
    else if (!strcmp(c, "usb")) {              /* usb CMD ARG: ARG to the end of the line (a path with spaces) */
        const char *arg = rest + strspn(rest, " "); arg += strcspn(arg, " "); arg += strspn(arg, " ");
        usb_cmd("%s %s", a1, arg); dreply("ok");
    }
#endif
#ifdef _WIN32
    else if (!strcmp(c, "menu")) { char b[3800]; win_menu_dump(atoi(a1), strchr(a1, '.') ? atoi(strchr(a1, '.') + 1) : -1, b, sizeof b); dreply("ok %s", b); }   /* menu N[.K] */
#endif
    else if (!strcmp(c, "quit")) { dreply("ok"); exit(0); }
    else dreply("err unknown: %s", l);
}
static void dbg_open(const char *path)
{
    if (!strncmp(path, "tcp:", 4)) {          /* tcp:PORT — on 127.0.0.1 (Windows: the only way) */
        struct sockaddr_in t; int one = 1;
        if ((dsock = socket(AF_INET, SOCK_STREAM, 0)) < 0) die("socket");
        setsockopt(dsock, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof one);
        memset(&t, 0, sizeof t); t.sin_family = AF_INET; t.sin_port = htons(atoi(path + 4));
        t.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(dsock, (struct sockaddr *)&t, sizeof t) < 0 || listen(dsock, 2) < 0) die(path);
        fprintf(stderr, "debug channel: %s\n", path);
        return;
    }
#ifdef _WIN32
    die("debug channel: tcp:PORT only");
#else
    {
    struct sockaddr_un a;
    if ((dsock = socket(AF_UNIX, SOCK_STREAM, 0)) < 0) die("socket");
    memset(&a, 0, sizeof a); a.sun_family = AF_UNIX; snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    unlink(path);
    if (bind(dsock, (struct sockaddr *)&a, sizeof a) < 0 || listen(dsock, 2) < 0) die(path);
    chmod(path, 0600);
    fprintf(stderr, "debug channel: %s\n", path);
    }
#endif
}
#ifdef _WIN32
static void dbg_fds(fd_set *rf)               /* the debug channel's sockets to wait on */
{
    if (dsock >= 0) FD_SET(dsock, rf);
    if (dcl >= 0) FD_SET(dcl, rf);
}
#endif
static void dbg_io(fd_set *rf)
{
    if (dsock >= 0 && FD_ISSET(dsock, rf)) {
        int fd = accept(dsock, 0, 0);
        if (fd >= 0) { if (dcl >= 0) sk_close(dcl); dcl = fd; dn = 0; }
    }
    if (dcl >= 0 && FD_ISSET(dcl, rf)) {
        int n = sk_read(dcl, dbuf + dn, sizeof dbuf - 1 - dn); char *nl;
        if (n <= 0) { sk_close(dcl); dcl = -1; return; }
        dn += n;
        while (dcl >= 0 && (nl = memchr(dbuf, '\n', dn))) {
            *nl = 0; if (nl > dbuf && nl[-1] == '\r') nl[-1] = 0;
            dcmd(dbuf);
            if (dcl < 0) break;
            dn -= nl + 1 - dbuf; memmove(dbuf, nl + 1, dn);
        }
        if (dn == (int)sizeof dbuf - 1) dn = 0;
    }
}

/* ---------- the main loop's parts common to the X window and Win32 (srwin.c) ---------- */
/* redirectInf: the server sends the DTU to another server of its failover group — the session of
   this token is there (utswitch -t of Xsetup and Xreset; utswitch -h, utselect):
     redirectInf redirectProps=tokenSet\075pseudo.SN\040doamgh\075true realId=SN authport=7009
                 realType=pseudo authipa=c0a83202 roamInitiated=false authtoken=pseudo.SN tokenSeq=1
   A DTU leaves this server, connects to authipa:authport (hex address) and says in its infoReq
   cause=redirect, the properties of redirectProps (\ooo: '=' and ' ') as its own parameters,
   realId, realType, roamInitiated (SRSS 4.0 logs of DTUs: CLAIMED ... PARAMETERS) */
static void redirect(const char *s)
{
    static const char *keys[] = { "realId", "realType", "roamInitiated" };
    const char *q; unsigned ipa = 0; int port = 7009, n = 0, i; char k[40], v[200];
    if (!(q = strstr(s, " authipa=")) || sscanf(q + 9, "%8x", &ipa) != 1 || !ipa) return;
    if ((q = strstr(s, " authport=")) && atoi(q + 10) > 0 && atoi(q + 10) < 65536) port = atoi(q + 10);
    redir[0] = 0;
    for (i = 0; i < 3; i++) {
        snprintf(k, sizeof k, " %s=", keys[i]);
        if ((q = strstr(s, k)) && sscanf(q + strlen(k), "%199s", v) == 1)
            n += snprintf(redir + n, sizeof redir - n, " %s=%s", keys[i], v);
    }
    if ((q = strstr(s, " redirectProps=")) && q[15] && q[15] != ' ') {
        redir[n++] = ' ';
        for (q += 15; *q && *q != ' ' && n < (int)sizeof redir - 1; q++) {
            int c = (unsigned char)*q;
            if (c == '\\' && q[1] >= '0' && q[1] <= '3' && q[2] >= '0' && q[2] <= '7' && q[3] >= '0' && q[3] <= '7') {
                c = (q[1] - '0') << 6 | (q[2] - '0') << 3 | (q[3] - '0'); q += 3;
            }
            if (c >= ' ') redir[n++] = c;
        }
        redir[n] = 0;
    }
    if (!redir[0]) strcpy(redir, " roamInitiated=false");            /* cause=redirect needs it set */
    paste_cancel(PC_CONN); dtu_fail = 0;
    sk_close(tsock); tsock = -1; memset(conns, 0, sizeof conns); cc = act = 0;
    srv.sin_addr.s_addr = htonl(ipa); srv.sin_port = htons(port); srvarg[0] = 0;
    snprintf(srvname, sizeof srvname, "%s", inet_ntoa(srv.sin_addr));
    fprintf(stderr, "redirect to %s:%d\n", srvname, port);
    srv_changed = 1; title();
    connect_7009();
}
/* TCP 7009: the server's lines (session, smart card) */
static void tcp_io(void)
{
    char line[1024];
    int n = sk_read(tsock, tbuf + tn, sizeof tbuf - 1 - tn); char *nl;
    if (n <= 0) {                          /* as a DTU: connect again */
        fprintf(stderr, "server closed the connection: reconnect in 2 s\n");
        paste_cancel(PC_CONN); dtu_fail = 24;
        sk_close(tsock); tsock = -1; memset(conns, 0, sizeof conns); cc = act = 0;
        reconnect_t = now() + 2;
        return;
    }
    tn += n; tbuf[tn] = 0; trx_t = now();
    while ((nl = memchr(tbuf, '\n', tn))) {
        char *s = tbuf; int l = nl - tbuf;
        *nl = 0; while (l > 0 && !*s) { s++; l--; }
        if (*s) fprintf(stderr, "S> %s\n", s);
        if (!strncmp(s, "redirectInf", 11) && strstr(s, " authipa=")) { redirect(s); return; }
        if (!strncmp(s, "connInf", 7)) {
            char *q = strstr(s, " tokenSeq="), *tq = strstr(s, " token=");
            paste_cancel(PC_SESSION); dtu_denied = strstr(s, "access=denied") != 0;
            if (card_in && card_rdr >= 0 && tq && strncmp(tq + 7, "pseudo.", 7)) {
                char tk[200], *dot;                /* the card of a reader: its token, as the server read it */
                sscanf(tq + 7, "%199s", tk);
                if ((dot = strchr(tk, '.'))) {
                    *dot = 0; snprintf(CARD, sizeof CARD, "%s", tk); snprintf(CARDID, sizeof CARDID, "%s", dot + 1);
                    title(); ui_card_changed();
                }
            }
            /* another session: clear the screen (a session started with a smaller resolution
               repaints only its part), measure it by the repaint */
            memset(fbuf, 0, (size_t)W * H * 3); dirty(0, 0, W, H); flush_screen();
            sess_w = sess_h = 0; sess_t = now() + 2.5;
            sprintf(line, "connRsp _=1 access=allowed pn=%d state=connected tokenSeq=%d "
                    "fw=%s hw=%s namespace=IEEE802 sn=%s\n", pn, q ? atoi(q + 10) : tokseq,
                    FW, HW, SN);
            tsend(line);
        } else if (!strncmp(s, "discInf", 7)) {
            if (strstr(s, "access=denied")) dtu_denied = 1;
            sprintf(line, "discRsp _=1 fw=%s hw=%s namespace=IEEE802 pn=%d sn=%s "
                    "state=disconnected\n", FW, HW, pn, SN);
            tsend(line);
        } else if (!strncmp(s, "controlSmartCard", 16)) {
            /* the server reads the card with APDUs (head = CLA INS P1 P2, tdata, rlen) */
            char tag[64] = "0", head[16] = "", td[600] = "", *q;
            const char *st = "6a82", *rec = "";
            if ((q = strstr(s, " tag="))) sscanf(q + 5, "%63s", tag);
            if ((q = strstr(s, " head="))) sscanf(q + 6, "%15s", head);
            if ((q = strstr(s, " tdata="))) sscanf(q + 7, "%599s", td);
            if (card_in && rdr_pass()) {          /* the card of a reader: it answers */
                char r[700];
                if (!sc_control(s, r, sizeof r)) snprintf(r, sizeof r, "apdu_result=0 proc_byte=00 rec_len=0000 status=6f00");
                snprintf(line, sizeof line, "infoSmartCard _=1 %s fw=%s hw=%s namespace=IEEE802 pn=%d sn=%s tag=%s\n",
                         r, FW, HW, pn, SN, tag);
                tsend(line);
                tn -= nl + 1 - tbuf; memmove(tbuf, nl + 1, tn);
                continue;
            }
            if (card_in && (card_emul || card_rdr >= 0)) {
                int k = emu_of(CARD);
                if (!strcasecmp(head, EMU[k].sel))           /* SELECT FILE */
                    st = (card_sel = !strcasecmp(td, EMU[k].fid)) ? "9000" : "6a82";
                else if (!strcasecmp(head, EMU[k].rd) && card_sel) { st = "9000"; rec = CARDID; }
                else if (strncasecmp(head, EMU[k].sel, 2)) st = "6e00";   /* CLA not supported */
                else if (strncasecmp(head + 2, "a4", 2)) st = "6d00";     /* INS not supported */
            }
            if (*rec)
                sprintf(line, "infoSmartCard _=1 apdu_result=1 fw=%s hw=%s namespace=IEEE802 pn=%d "
                        "proc_byte=00 rec_data=%s rec_len=%04x sn=%s status=%s tag=%s\n", FW, HW,
                        pn, rec, (unsigned)strlen(rec) / 2, SN, st, tag);
            else
                sprintf(line, "infoSmartCard _=1 apdu_result=1 fw=%s hw=%s namespace=IEEE802 pn=%d "
                        "proc_byte=00 rec_len=0000 sn=%s status=%s tag=%s\n", FW, HW, pn, SN, st,
                        tag);
            tsend(line);
            fprintf(stderr, "APDU %s %s -> %s\n", head, td, st);
        }
        tn -= nl + 1 - tbuf; memmove(tbuf, nl + 1, tn);
    }
}
/* UDP: the drawing, sound and the rest of the server's streams */
static void udp_io(void)
{
    struct sockaddr_in a; socklen_t al;
    unsigned char b[65536]; int n;
    al = sizeof a;
    while ((n = recvfrom(usock, (char *)b, sizeof b, 0, (struct sockaddr *)&a, &al)) > 0) {
        struct conn *k, *old = conns;
        for (k = conns; k < conns + NCONN; k++) {
            if (k->last > 0 && k->a.sin_addr.s_addr == a.sin_addr.s_addr &&
                k->a.sin_port == a.sin_port) break;
            if (k->last < old->last) old = k;
        }
        int fresh = 0;
        if (k == conns + NCONN) { k = old; fresh = 1; }   /* new server connection (or reuse the oldest) */
        else if (n >= 16 && k->npk && !g16(b + 4) &&
                 (k->heard || (((g16(b) - k->ack - 1) & 0xffff) >= 0x8000 && now() - k->t0 > 2)))
            /* a known address, but the stream starts over: a new server (Xsun after a logout, utaudio)
               got the UDP port of an earlier one still remembered here (SRSS picks the ports at random
               from 40000-42000). Header [4] echoes our round, and is 0 until the server hears us (the
               first packets of a stream, in all the captures; we never send round 0) — so a 0 from a
               server that has echoed before, or in a late packet of a stream that is not just starting,
               is another server. Taken for the old stream, its packets look late and are dropped (or
               look like a gap), startup() is not sent: a black screen, and the keys go to the dead
               connection (532 and 530, 2026-11-11: once in about 300 logouts) */
            fresh = 2;
        if (fresh) {
            if (act == k) act = 0;
            memset(k, 0, sizeof *k); k->a = a; k->rnd = 2; k->t0 = now();
            fprintf(stderr, fresh == 1 ? "connection from port %d\n" :
                    "connection from port %d: a new stream on the port of an earlier server\n", ntohs(a.sin_port));
            cc = k; if (!act) act = k;
            startup();
        }
        if (n >= 16 && g16(b + 4)) k->heard = 1;
        k->last = now(); cc = k;
        packet(b, n);
        {   fd_set f2; struct timeval z = {0, 0}; FD_ZERO(&f2); FD_SET(usock, &f2);
            if (select(usock + 1, &f2, 0, 0, &z) <= 0) break; }
        al = sizeof a;
    }
    flush_screen();
}
#ifndef _WIN32
static void paste_begin(void)                 /* the keys released: ask for the local CLIPBOARD */
{
    XConvertSelection(dpy, XInternAtom(dpy, "CLIPBOARD", False), XInternAtom(dpy, "UTF8_STRING", False),
                      XInternAtom(dpy, "SRCLIENT_PASTE", False), win, CurrentTime);
    paste_req = 2;
}
#endif
/* the UDP socket (its port: pn), TCP 7009 to SERVER */
static void net_start(const char *server)
{
    struct sockaddr_in a; socklen_t al; struct hostent *he; int c;
    if ((usock = socket(AF_INET, SOCK_DGRAM, 0)) < 0) die("socket");
    memset(&a, 0, sizeof a); a.sin_family = AF_INET;
    if (bind(usock, (struct sockaddr *)&a, sizeof a) < 0) die("bind");
    /* big receive buffer (Solaris: up to udp_max_buf, 2 MB by default) */
    for (c = 8 << 20; c >= 256 << 10; c /= 2)
        if (setsockopt(usock, SOL_SOCKET, SO_RCVBUF, (char *)&c, sizeof c) == 0) break;
    al = sizeof a; getsockname(usock, (struct sockaddr *)&a, &al); pn = ntohs(a.sin_port);
    if (!mock && !sn_auto && sn_lock() < 0) {
        fprintf(stderr, "terminal %s: another srclient on this host has it: not connecting\n", SN);
#ifdef NO_UI
        exit(1);
#endif
        sn_busy = 1;
    }
    if (mock) snprintf(srvname, sizeof srvname, "%s", server);
    else {
        char list[400], *p, *e;               /* SERVER[,SERVER…]: the first one and the alternates */
        memset(&srv, 0, sizeof srv); srv.sin_family = AF_INET; srv.sin_port = htons(7009);
        snprintf(list, sizeof list, "%s", server); nsrvs = isrv = 0;
        for (p = list; p && *p && nsrvs < (int)(sizeof srvs / sizeof *srvs); p = e) {
            if ((e = strchr(p, ','))) *e++ = 0;
            if ((he = gethostbyname(p))) memcpy(&srvs[nsrvs++], he->h_addr, 4);
            else if (e || nsrvs) fprintf(stderr, "server %s: unknown host, not in the list\n", p);
        }
        if (nsrvs) {
            srv.sin_addr = srvs[0];
            snprintf(srvname, sizeof srvname, "%s", inet_ntoa(srv.sin_addr));
        } else {                              /* no network yet, the resolver away: tried again every 3 s */
            if ((e = strchr(list, ','))) *e = 0;          /* (all of them cut at the commas: the first) */
            snprintf(srvarg, sizeof srvarg, "%.127s", list); snprintf(srvname, sizeof srvname, "%.127s", list);
        }
        connect_7009();
    }
}
/* the periodic part: cards, reconnection, the paste, the microphone, keep-alives */
static void tick(double t)
{
    static double last_cb, last_ka; char line[1024];
    if (card_req) { card(card_req == 1); card_req = 0; }
    if (card_swap_t > 0 && now() >= card_swap_t) {
        char *dot = strchr(card_swap_tok, '.');
        card_swap_t = 0;
        if (dot && !card_in) {
            *dot = 0; snprintf(CARD, sizeof CARD, "%s", card_swap_tok); snprintf(CARDID, sizeof CARDID, "%s", dot + 1);
            card(1);
        }
    }
    if (reconnect_t > 0 && now() >= reconnect_t && !mock) connect_7009();
    if (sess_t > 0 && now() >= sess_t) {
        sess_t = 0;
        if (sess_w >= W && sess_h >= H) sess_w = sess_h = 0;
        if (sess_w) fprintf(stderr, "the session is %dx%d (started with another resolution)\n", sess_w, sess_h);
        ui_session_size();
    }
    /* a held key: repeat the keyboard state every 0.5 s, as a DTU does (dtu-s6.pcap) — without
       it Xsun does not autorepeat */
    if (nkeys && act && t - last_kbd > 0.5 && pqi >= pqn) send_kbd();
    if (paste_req == 1 && !shiftmask && !nkeys) paste_begin();
    pq_step(); dq_step();
    ui_tick(t);
    sc_poll(t);
    if (clip_t > 0) { if (t - clip_t > 4) clip_t = 0; else clip_take(); }
    if (sync_pend && !shiftmask && !nkeys) sync_layout();
    if (alen && t - alast > 0.1) { audio_out(); alen = 0; aseqn = 0xffffffff; }   /* end of sound */
    mic_tick(t);
    if (act && t - last_cb > 0.5) {
        unsigned char b[32]; int n = word(b, 0xcb); memcpy(b + n, CB, sizeof CB);
        cc = act; usend(b, n + sizeof CB, 1); last_cb = t;
    }
    if (t - last_ka > 20) {
        sprintf(line, "keepAliveReq _=1 state=connected pn=%d fw=%s hw=%s namespace=IEEE802 sn=%s\n",
                pn, FW, HW, SN);
        if (last_ka > 0) tsend(line);
        last_ka = t;
    }
    /* the server answers every keepAliveReq (keepAliveCnf). Silent for two of them and more: its host
       has gone without closing the connection (power, network) — connect again; no answer to that:
       the next server of the list (connect_fail) */
    if (tsock >= 0 && !tconnecting && trx_t > 0 && t - trx_t > 50) {
        fprintf(stderr, "server %s is silent for %d s: reconnect\n", srvname, (int)(t - trx_t));
        paste_cancel(PC_CONN); dtu_fail = 27;
        sk_close(tsock); tsock = -1; memset(conns, 0, sizeof conns); cc = act = 0;
        reconnect_t = now();
    }
}
#ifndef _WIN32
int main(int argc, char **argv)
{
    int c, xfd;

    int gset = 0;
    const char *dpath = 0;
    while ((c = getopt(argc, argv, "g:n:c:C:a:k:eLKD:M")) != -1) {
        if (c == 'g') gset = sscanf(optarg, "%dx%d", &W, &H) == 2;
        else if (c == 'D') dpath = optarg;
        else if (c == 'M') mock = 1;
        else if (c == 'K') kiosk = 1;
        else if (c == 'n') { strncpy(SN, optarg, sizeof SN - 1); sn_auto = 0; }
        else if ((c == 'c' || c == 'C') && strchr(optarg, '.')) {
            strncpy(CARD, optarg, sizeof CARD - 1); *strchr(CARD, '.') = 0;
            strncpy(CARDID, strchr(optarg, '.') + 1, sizeof CARDID - 1);
            card_in = c == 'c';
        }
        else if (c == 'k') kbdlayout = atoi(optarg) & 0xff;
        else if (c == 'e') card_emul = 1;
        else if (c == 'L') lsync = 0;
        else if (c == 'a') {
            if ((afd = open(optarg, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) die(optarg);
#ifdef __sun
            {   audio_info_t ai; AUDIO_INITINFO(&ai);   /* fails harmlessly on a plain file */
                ai.play.sample_rate = 48000; ai.play.channels = 2; ai.play.precision = 16;
                ai.play.encoding = AUDIO_ENCODING_LINEAR; ioctl(afd, AUDIO_SETINFO, &ai); }
#endif
        }
        else optind = argc;
    }
    if (mock && optind >= argc) argv[--optind] = "192.168.0.1";
    if (mock && !SN[0]) strcpy(SN, "080020fe0002");
    if (optind >= argc) {
        fprintf(stderr, "usage: srclient [-g WxH] [-n SN] [-c|-C CARDTYPE.ID [-e]] [-a AUDIOFILE] [-k LAYOUT] [-L] [-K] [-D SOCKET] [-M] SERVER\n");
        return 2;
    }
    if (getenv("SR_LAYOUT_WAIT")) lay_wait = atof(getenv("SR_LAYOUT_WAIT"));
    gettimeofday(&t0, 0);
    signal(SIGPIPE, SIG_IGN);              /* -a pipe closed: keep running without sound */
    signal(SIGUSR1, on_signal); signal(SIGUSR2, on_signal);

    /* X window: the application window with the DTU screen in it */
    setlocale(LC_CTYPE, "");                  /* the menu: UTF-8 text, input of names */
    if (!(dpy = XOpenDisplay(0))) { fprintf(stderr, "cannot open display\n"); return 1; }
    XSetErrorHandler(xerror);
    vis = DefaultVisual(dpy, DefaultScreen(dpy)); depth = DefaultDepth(dpy, DefaultScreen(dpy));
    if (depth < 24) { fprintf(stderr, "need a 24-bit display\n"); return 1; }
    if (kiosk && !gset) { W = DisplayWidth(dpy, DefaultScreen(dpy)); H = DisplayHeight(dpy, DefaultScreen(dpy)); }
#ifndef NO_UI
    else if (!gset) ui_start_res(&W, &H);    /* saved, else 1680x1050 if it fits */
#endif
    screen_alloc();
    ui_init(argc, argv);
    if (kiosk) ui_fullscreen(1);
    {   int op, err, maj = XkbMajorVersion, min = XkbMinorVersion; XkbStateRec st;
        if (XkbQueryExtension(dpy, &op, &xkb_ev, &err, &maj, &min)) {
            XkbSelectEventDetails(dpy, XkbUseCoreKbd, XkbStateNotify, XkbGroupStateMask, XkbGroupStateMask);
            if (XkbGetState(dpy, XkbUseCoreKbd, &st) == Success) hgroup = st.group;
        } else xkb_ev = -1;
        if (getenv("SR_DEBUG")) fprintf(stderr, "xkb event base %d, group %d\n", xkb_ev, hgroup);
    }
    xfd = ConnectionNumber(dpy);

    net_start(argv[optind]);
    title();                                  /* with the server */
    if (mock) mock_screen();
    ui_status_redraw();
    if (dpath) dbg_open(dpath);

    for (;;) {
        fd_set rf, wf; struct timeval tv; int r, mfd;
        FD_ZERO(&rf); FD_ZERO(&wf); FD_SET(usock, &rf); FD_SET(xfd, &rf);
        if (tsock >= 0) FD_SET(tsock, tconnecting ? &wf : &rf);
        mfd = tsock > usock ? tsock : usock; if (xfd > mfd) mfd = xfd;
        ui_fds(&rf, &mfd);
        if (dsock >= 0) { FD_SET(dsock, &rf); if (dsock > mfd) mfd = dsock; }
        if (dcl >= 0) { FD_SET(dcl, &rf); if (dcl > mfd) mfd = dcl; }
        if (mic_fd >= 0) { FD_SET(mic_fd, &rf); if (mic_fd > mfd) mfd = mic_fd; }
        tv.tv_sec = 0; tv.tv_usec = XPending(dpy) ? 0 : pqi < pqn || ndq || (mic_live && mic_fd < 0) ? 4000 : 50000;
        r = select(mfd + 1, &rf, &wf, 0, &tv);
        if (r < 0 && errno != EINTR) die("select");
        if (r > 0 && tsock >= 0 && tconnecting && FD_ISSET(tsock, &wf)) connect_done();
        if (tsock >= 0 && tconnecting && now() - tconn_t > 10) connect_fail("timed out", 27);
        if (r > 0) ui_io(&rf);
        if (r > 0) dbg_io(&rf);
        if (r > 0 && mic_fd >= 0 && FD_ISSET(mic_fd, &rf)) mic_read();
        if (r > 0 && tsock >= 0 && FD_ISSET(tsock, &rf)) tcp_io();
        if (r > 0 && FD_ISSET(usock, &rf)) udp_io();
        while (XPending(dpy)) {
            XEvent e; XNextEvent(dpy, &e);
            if (xkb_ev >= 0 && e.type == xkb_ev && ((XkbEvent *)&e)->any.xkb_type == XkbStateNotify) {
                hgroup = ((XkbEvent *)&e)->state.group;
                if (getenv("SR_DEBUG")) fprintf(stderr, "xkb group %d, session %d\n", hgroup, sgroup);
                sync_layout(); continue;
            }
            if (ui_event(&e)) continue;           /* menu, status bar, dialogs */
            switch (e.type) {
            case Expose: if (e.xexpose.window != win) break;
                dirty(e.xexpose.x, e.xexpose.y, e.xexpose.width, e.xexpose.height);
                flush_screen(); break;
            case KeyPress: key(&e.xkey, 1); break;
            case KeyRelease:
                if (XEventsQueued(dpy, QueuedAfterReading)) {   /* drop X autorepeat */
                    XEvent nx; XPeekEvent(dpy, &nx);
                    if (nx.type == KeyPress && nx.xkey.time == e.xkey.time &&
                        nx.xkey.keycode == e.xkey.keycode) { XNextEvent(dpy, &nx); break; }
                }
                key(&e.xkey, 0); break;
            case MotionNotify: if (e.xmotion.window != win) break;
                mx = e.xmotion.x; my = e.xmotion.y; send_mouse(); break;
            case ButtonPress: case ButtonRelease: {
                if (e.xbutton.window != win) break;
                /* c2 button bits: 1, 2, 4 — buttons 1-3; 8, 0x10 — 4, 5 (wheel up/down) */
                int bit = e.xbutton.button == 1 ? 1 : e.xbutton.button == 2 ? 2 :
                          e.xbutton.button == 3 ? 4 : e.xbutton.button == 4 ? 8 :
                          e.xbutton.button == 5 ? 0x10 : 0;
                mx = e.xbutton.x; my = e.xbutton.y;
                if (bit) { if (e.type == ButtonPress) buttons |= bit; else buttons &= ~bit; }
                send_mouse(); break; }
            case FocusOut: if (nkeys || shiftmask) { nkeys = 0; shiftmask = 0; send_kbd(); } break;
            case FocusIn: sync_layout(); break;
            case SelectionRequest: clip_request(&e.xselectionrequest); break;
            case SelectionNotify:
                if (paste_req == 2) {
                    Atom ty; int fmt; unsigned long nit, rest; unsigned char *data = 0;
                    paste_req = 0;
                    if (e.xselection.property != None &&
                        XGetWindowProperty(dpy, win, e.xselection.property, 0, 1 << 20, True,
                                           AnyPropertyType, &ty, &fmt, &nit, &rest, &data) == Success &&
                        data && fmt == 8 && nit) paste_text(data, nit);
                    else if (e.xselection.selection != XA_PRIMARY) {   /* CLIPBOARD empty: PRIMARY */
                        XConvertSelection(dpy, XA_PRIMARY, XInternAtom(dpy, "UTF8_STRING", False),
                                          XInternAtom(dpy, "SRCLIENT_PASTE", False), win, CurrentTime);
                        paste_req = 2;
                    } else fprintf(stderr, "paste: clipboard empty\n");
                    if (data) XFree(data);
                }
                break;
            }
        }
        tick(now());
        XFlush(dpy);
    }
}
#endif
