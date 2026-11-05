/*
 * srusb.c — USB passthrough of the software Sun Ray client: flash drives (and other USB mass
 * storage, CD/DVD drives) plugged into this Linux host go to the session of terminal SN on the
 * SRSS 4.0 server, as from the USB ports of a DTU. Protocol: docs/srss-client/notes.md, "USB".
 *   TCP 7011 (utdevmgrd): "connect", "device ..."/"unit ..." of each device, "detach"; the server
 *   answers "allocate ... owner=IP:PORT" and connects (utstoraged) to termip (here: PORT -p) —
 *   "UT" messages: open/close pipe, control, bulk in/out, done on the device through usbfs.
 * Linux only: cc -O2 -o srusb srusb.c
 * Usage: srusb [-n SN] [-p PORT] [-a] [-d SPEC]... [-v] SERVER  |  srusb -l
 *   By default the devices plugged in after the start are passed (mass storage: an interface of
 *   class 8); -a: also those present at the start; -d SPEC: only devices matching SPEC (VID:PID,
 *   serial number or sysfs name like 3-2), present or plugged in later. The device is detached
 *   from its host driver while passed; on exit (SIGINT, SIGTERM) or unplug it is announced as
 *   removed and given back.
 *   -l: list USB mass storage of this host. Needs write access to /dev/bus/usb: root, or the udev
 *   rule 70-srusb.rules (logind gives the user of the local session access to USB mass storage).
 *   A device mounted on this host is unmounted first (gio, then udisksctl). -v: log the messages.
 *   -c: run by the window (srclient): events on stdout — "dev SYS host|passed disk|cd VID:PID SERIAL
 *   BYTES NAME", "del SYS", "msg TEXT", "act SYS io|sync|replug|idle" (transfers; a folder: also its
 *   changes not yet applied or the folder not yet re-read, plugging in again); commands on stdin — "pass SYS", "release SYS", "auto 0|1"
 *   (pass new devices when plugged in), "serial PATH|pty[:LINK]|off" (srser.c; events "ser dev PATH",
 *   "ser pty PATH LINK", "ser off"); exits when stdin is closed.
 *   Folders as drives (vdisk.c): -f DIR (repeated), "dir PATH" on stdin ("release dirN"); the
 *   changes made on the server come back to the folder. Tests without a server: -T DIR IMG (the
 *   volume into a file), -S DIR IMG (IMG changed by mtools as the server's writes -> DIR).
 *   Serial port (srser.c): -s DEV — a tty of this host (/dev/ttyUSB0), -s pty[:LINK] — a
 *   pseudo-terminal (LINK — a symbolic link to its slave); SR_SERIAL — the same.
 */
#define _GNU_SOURCE
#ifdef _WIN32
#define _FILE_OFFSET_BITS 64
#endif
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <ctype.h>
#include <wctype.h>
#ifdef _WIN32
#include "srusbw.h"
#else
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <glob.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <linux/usbdevice_fs.h>
#define sk_close close
#define sk_read read
#define sk_write write
#endif

#define SYS "/sys/bus/usb/devices"
#define NDEV 16
#define NCL 8
#define CTL_TMO 5000                     /* ms */
#define BULK_TMO 20000                   /* a CD drive spins up */
/* status of a failed transfer (negative): DTU sends 0xfff0fffX; utstoraged treats X == 4 as a
   stall (bulk_only_xfer: clear halt, reset recovery) */
#define E_STALL 0xfff0fff4UL
#define E_FAIL  0xfff0fffbUL
#define E_GONE  0xfff0fffeUL

struct vdisk;
struct dev {
    int used, fd, n, devid, conf, nif, ifno[32], hidden;   /* hidden: a folder being plugged in again */
    struct vdisk *v; time_t replug;                         /* v: a folder (vdisk.c), not a device */
    struct wd *w;                                           /* Windows: a drive passed through (srusbw.c) */
    double io_t; int act;                                   /* the last transfer; the state shown (-c) */
    int cl; double lost_t;                                  /* the 7777 connection serving it; lost: when */
    double drain_t;                                         /* given back: since then waiting for the server's quiet */
    int sink, sst; unsigned stag, sleft; unsigned char sstat, sop;   /* pulled out while draining: Bulk-Only */
    unsigned long long sunk;                                /* bytes the server wrote after it, thrown away */
    char sys[64], manuf[128], prod[128], serial[128], owner[64];
    unsigned char dd[18], cd[4096]; int cdlen;
};
static struct dev devs[NDEV];
static struct cl { int fd, n; unsigned char b[70000]; } cls[NCL];
static char SN[32] = "080020fe00a0", termip[64];
static int dm = -1, lsn = -1, port = 7777, all, verbose, nspec, devid = 16, dmbuf_n;
static char *spec[16], dmbuf[8192], *server;
static time_t t0;
static volatile int quit;

static void logm(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void logm(const char *f, ...)
{
    va_list ap; time_t t = time(0); char b[1200]; int n;
    n = strftime(b, 40, "%H:%M:%S srusb: ", localtime(&t));
    va_start(ap, f); n += vsnprintf(b + n, sizeof b - n - 1, f, ap); va_end(ap);
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    if (write(2, b, n) < 0) return;                /* one write: no mix with srclient's lines */
}
static void p16(unsigned char *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static void p32(unsigned char *p, unsigned long v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static unsigned g16(const unsigned char *p) { return p[0] << 8 | p[1]; }
static unsigned le16(const unsigned char *p) { return p[0] | p[1] << 8; }

#ifndef _WIN32
static int rdfile(const char *dir, const char *name, char *buf, int sz)
{
    char p[512]; int fd, n; snprintf(p, sizeof p, "%s/%s", dir, name);
    if ((fd = open(p, O_RDONLY)) < 0) { buf[0] = 0; return -1; }
    n = read(fd, buf, sz - 1); close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' ')) buf[--n] = 0;
    return n;
}
#endif
/* string for the 7011 line: no spaces (DTU writes "_") */
static void tok(char *s) { for (; *s; s++) if (*s <= ' ' || *s == '=' || *s == ';' || *s > '~') *s = '_'; }
static void ser_announce(void);           /* srser.c */
static void ser_allocate(const char *l);
static void ser_switch(const char *spec);

/* ---------- TCP 7011 ---------- */
static void dmsend(const char *s)
{
    if (dm < 0) return;
    if (verbose) logm("7011> %.*s", (int)strlen(s) - 1, s);
    if (sk_write(dm, s, strlen(s)) < 0) { logm("7011: write: %s", strerror(errno)); sk_close(dm); dm = -1; }
}
static unsigned tsec(void) { return (unsigned)(time(0) - t0) + 0x1000; }

static void b64(const unsigned char *d, int n, char *o)
{
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int i, bits = 0; unsigned acc = 0;
    for (i = 0; i < n; i++) {
        acc = (acc << 8 | d[i]) & 0xffff; bits += 8;      /* at most 13 bits are pending */
        while (bits >= 6) { bits -= 6; *o++ = a[(acc >> bits) & 63]; }
    }
    if (bits) *o++ = a[(acc << (6 - bits)) & 63];
    *o = 0;
}

static void announce(struct dev *d)
{
    char l[12000], s[400], c64[6000]; const unsigned char *p; int first = 1;
    sprintf(l, "device term=IEEE802.%s bus=usb usb.curconf=0 rddver=1,2 devid=%d owner fda=no "
            "termip=%s callme=dtu nunits=%d class=%d.%d.%d prod=%u.%u.%x usb.devidx=%d.%d.%d "
            "usb.devmisc=18.%d.1 usb.usb=%x usb.maxpkt=%x", SN, d->devid, termip, d->nif,
            d->dd[4], d->dd[5], d->dd[6], le16(d->dd + 8), le16(d->dd + 10), le16(d->dd + 12),
            d->dd[14], d->dd[15], d->dd[16], d->dd[17],
            le16(d->dd + 2) > 0x210 ? 0x210 : le16(d->dd + 2), d->dd[7] > 64 ? 64 : d->dd[7]);
    if (d->manuf[0]) { sprintf(s, " manuf=?ucs-2:x-ms-0409;%s", d->manuf); strcat(l, s); }
    if (d->prod[0]) { sprintf(s, " model=?ucs-2:x-ms-0409;%s", d->prod); strcat(l, s); }
    if (d->serial[0]) { sprintf(s, " serial=?ucs-2:x-ms-0409;%s", d->serial); strcat(l, s); }
    sprintf(s, " addr=1.1.2.%d t=%x\n", d->n, tsec()); strcat(l, s);
    dmsend(l);
    b64(d->cd, d->cdlen, c64);
    for (p = d->cd; p + 2 <= d->cd + d->cdlen && p[0] >= 2; p += p[0])
        if (p[1] == 4 && p + 9 <= d->cd + d->cdlen) {
            sprintf(l, "unit term=IEEE802.%s bus=usb rddver=1,2 addr=1.1.2.%d devid=%d unitid=%d.%d.%d "
                    "class=%d.%d.%d owner%s%s%s t=%x\n", SN, d->n, d->devid, d->cd[5], p[2], p[3],
                    p[5], p[6], p[7], first ? " usb.conf=+" : "", first ? c64 : "", first ? "-" : "",
                    tsec());
            dmsend(l); first = 0;
        }
}
static void unannounce(struct dev *d)
{
    char l[512]; const unsigned char *p;
    for (p = d->cd; p + 2 <= d->cd + d->cdlen && p[0] >= 2; p += p[0])
        if (p[1] == 4 && p + 9 <= d->cd + d->cdlen) {
            sprintf(l, "unit term=IEEE802.%s bus=usb rddver=1,2 addr=1.1.2.%d devid=%d unitid=%d.%d.%d "
                    "class=%d.%d.%d owner t=%x\n", SN, d->n, d->devid, d->cd[5], p[2], p[3], p[5],
                    p[6], p[7], tsec());
            dmsend(l);
        }
    sprintf(l, "detach term=IEEE802.%s bus=usb addr=1.1.2.%d devid=%d t=%x\n", SN, d->n, d->devid, tsec());
    dmsend(l);
}
static void dev_owner_line(struct dev *d, const char *uid)
{
    char l[512];
    sprintf(l, "device term=IEEE802.%s bus=usb usb.curconf=%d rddver=1,2 devid=%d owner=%s uid=%s "
            "lease=none fda=no addr=1.1.2.%d t=%x\n", SN, d->conf, d->devid, d->owner, uid, d->n, tsec());
    dmsend(l);
}

static void dm_connect(void)
{
    struct sockaddr_in a; socklen_t al = sizeof a; struct hostent *he; int i, one = 1;
    if (!(he = gethostbyname(server))) { logm("unknown host %s", server); return; }
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(7011);
    memcpy(&a.sin_addr, he->h_addr, 4);
    if ((dm = socket(AF_INET, SOCK_STREAM, 0)) < 0) return;
    if (connect(dm, (struct sockaddr *)&a, sizeof a) < 0) {
        logm("connect %s:7011: %s", server, strerror(errno)); sk_close(dm); dm = -1; return;
    }
    setsockopt(dm, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
    getsockname(dm, (struct sockaddr *)&a, &al);
    sprintf(termip, "%s:%d", inet_ntoa(a.sin_addr), port);
    logm("connected to %s:7011, termip %s, terminal %s", server, termip, SN);
    dmbuf_n = 0;
    dmsend("connect\n");
    /* the hubs of a DTU (owned by the DTU itself), then the passed devices */
    {   char l[600];
        sprintf(l, "device term=IEEE802.%s bus=usb usb.curconf=1 rddver=1,2 devid=1 owner fda=no termip=%s "
                "callme=dtu nunits=1 class=0.0.0 prod=0.0.0 usb.devidx=0.0.0 usb.devmisc=18.1.0 usb.usb=1 "
                "usb.maxpkt=8 addr=1.1 t=%x\n", SN, termip, tsec()); dmsend(l);
        sprintf(l, "unit term=IEEE802.%s bus=usb rddver=1,2 addr=1.1 devid=1 unitid=1.0.0 class=9.1.0 "
                "owner=DTU usb.conf=+CQIZAAEBAGAACQQAAAEJAQAABwWBAwEAIA- t=%x\n", SN, tsec()); dmsend(l);
        sprintf(l, "device term=IEEE802.%s bus=usb usb.curconf=1 rddver=1,2 devid=2 owner fda=no termip=%s "
                "callme=dtu nunits=1 class=9.0.0 prod=1033.80.100 usb.devidx=0.0.0 usb.devmisc=18.1.1 "
                "usb.usb=200 usb.maxpkt=40 addr=1.1.2 t=%x\n", SN, termip, tsec()); dmsend(l);
        sprintf(l, "unit term=IEEE802.%s bus=usb rddver=1,2 addr=1.1.2 devid=2 unitid=1.0.0 class=9.0.0 "
                "owner=DTU usb.conf=+CQIZAAEBAOAyCQQAAAEJAAAABwWBAwEA/w- t=%x\n", SN, tsec()); dmsend(l);
    }
    ser_announce();
    for (i = 0; i < NDEV; i++) if (devs[i].used && !devs[i].sink) announce(&devs[i]);
}

/* key=value of a 7011 line */
static int kv(const char *l, const char *k, char *v, int sz)
{
    const char *p = l; int kl = strlen(k), n = 0;
    while ((p = strstr(p, k))) {
        if ((p == l || p[-1] == ' ') && p[kl] == '=') {
            p += kl + 1;
            while (*p && *p != ' ' && n < sz - 1) v[n++] = *p++;
            v[n] = 0; return 1;
        }
        p += kl;
    }
    v[0] = 0; return 0;
}
static struct dev *dev_by_n(int n)
{
    int i;
    for (i = 0; i < NDEV; i++) if (devs[i].used && !devs[i].hidden && devs[i].n == n) return &devs[i];
    return 0;
}
static void dm_line(char *l)
{
    char addr[64], unit[32], uid[16], cl[64]; struct dev *d; const char *q;
    if (!*l) return;
    if (verbose || strncmp(l, "beat", 4)) logm("7011< %s", l);
    if (!strncmp(l, "allocate ", 9) && strstr(l, " bus=ser ")) { ser_allocate(l); return; }
    if (strncmp(l, "allocate ", 9) || !kv(l, "addr", addr, sizeof addr)) return;
    if (strncmp(addr, "1.1.2.", 6) || !(d = dev_by_n(atoi(addr + 6)))) return;
    kv(l, "owner", d->owner, sizeof d->owner); kv(l, "uid", uid, sizeof uid);
    if (!kv(l, "unitid", unit, sizeof unit)) { dev_owner_line(d, uid); return; }
    /* the interface of unitid C.I.A */
    {   char ln[600]; const unsigned char *p; int ci, ii, ai; sscanf(unit, "%d.%d.%d", &ci, &ii, &ai);
        strcpy(cl, "0.0.0");
        for (p = d->cd; p + 9 <= d->cd + d->cdlen && p[0] >= 2; p += p[0])
            if (p[1] == 4 && p[2] == ii && p[3] == ai) { sprintf(cl, "%d.%d.%d", p[5], p[6], p[7]); break; }
        q = d->owner;
        sprintf(ln, "unit term=IEEE802.%s bus=usb rddver=1,2 addr=%s devid=%d unitid=%s class=%s owner=%s "
                "uid=%s lease=none fda=no t=%x\n", SN, addr, d->devid, unit, cl, q, uid, tsec());
        dmsend(ln);
    }
}
static void dm_read(void)
{
    int n = sk_read(dm, dmbuf + dmbuf_n, sizeof dmbuf - 1 - dmbuf_n); char *nl, *s;
    if (n <= 0) { logm("7011: server closed the connection"); sk_close(dm); dm = -1; return; }
    dmbuf_n += n;
    while ((nl = memchr(dmbuf, '\n', dmbuf_n))) {
        *nl = 0; s = dmbuf; while (s < nl && !*s) s++;
        dm_line(s);
        dmbuf_n -= nl + 1 - dmbuf; memmove(dmbuf, nl + 1, dmbuf_n);
    }
    if (dmbuf_n == sizeof dmbuf - 1) dmbuf_n = 0;
}

/* ---------- devices ---------- */
static void vd_free(struct vdisk *v);
#ifdef _WIN32
#include "srusbw.c"
#else
/* USB devices of this host: mass storage ones are listed (-c: "dev"/"del" lines on stdout) and
   passed on request ("pass SYS" on stdin), or automatically when plugged in (auto, default) */
struct hd {
    char sys[64], vp[16], serial[128], name[160], blk[32];
    int storage, st, first;              /* st: 0 just plugged (no block device yet), 1 host, 2 passed */
    time_t t; unsigned long long size;
};
static struct hd hds[64]; static int nhd, autop = 1, ctl;
static int sinkp;                        /* a drive pulled out of this host while in the session: 0 — gone at
                                            once, as from a DTU (the server may hang, see dev_unplugged);
                                            1 — srusb answers for it until the server is quiet ("sink 1") */

static int is_storage(const char *sys)
{
    char p[300], v[16]; DIR *dd; struct dirent *e; int r = 0;
    snprintf(p, sizeof p, SYS "/%s", sys);
    if (!(dd = opendir(p))) return 0;
    while ((e = readdir(dd)))
        if (strchr(e->d_name, ':')) {
            char ip[600]; snprintf(ip, sizeof ip, "%s/%s", p, e->d_name);
            if (rdfile(ip, "bInterfaceClass", v, sizeof v) > 0 && strtol(v, 0, 16) == 8) r = 1;
        }
    closedir(dd);
    return r;
}
/* the disk of the device on this host (sdb, sr0): its sysfs directory, else "" */
static void blkdir(const char *sys, char *out, int sz)
{
    char pat[300]; glob_t g;
    out[0] = 0;
    snprintf(pat, sizeof pat, SYS "/%s/%s:*/host*/target*/*/block/*", sys, sys);
    if (glob(pat, 0, 0, &g) == 0 && g.gl_pathc) snprintf(out, sz, "%s", g.gl_pathv[0]);
    globfree(&g);
}
/* ID_FS_LABEL of a block device (sysfs dir) from the udev database */
static int udev_label(const char *dir, char *lab, int sz)
{
    char dv[32], p[80], l[400]; FILE *f; int got = 0;
    if (rdfile(dir, "dev", dv, sizeof dv) <= 0) return -1;
    snprintf(p, sizeof p, "/run/udev/data/b%s", dv);
    if (!(f = fopen(p, "r"))) return -1;
    while (fgets(l, sizeof l, f))
        if (!strncmp(l, "E:ID_FS_LABEL=", 14)) { l[strcspn(l, "\n")] = 0; snprintf(lab, sz, "%s", l + 14); got = 1; }
    fclose(f);
    return got;
}
/* size and volume label (the disk's or its first labelled partition's) */
static int blkinfo(struct hd *h)
{
    char bd[300], v[32], pat[400], lab[128] = ""; glob_t g; size_t i; int known;
    blkdir(h->sys, bd, sizeof bd);
    if (!bd[0]) return 0;
    snprintf(h->blk, sizeof h->blk, "%s", strrchr(bd, '/') + 1);
    if (rdfile(bd, "size", v, sizeof v) > 0) h->size = strtoull(v, 0, 10) * 512;
    known = udev_label(bd, lab, sizeof lab) >= 0;
    snprintf(pat, sizeof pat, "%s/%s*", bd, h->blk);
    if (!lab[0] && glob(pat, 0, 0, &g) == 0) {
        for (i = 0; i < g.gl_pathc && !lab[0]; i++) udev_label(g.gl_pathv[i], lab, sizeof lab);
        globfree(&g);
    }
    if (lab[0]) { snprintf(h->name, sizeof h->name, "%s", lab); tok(h->name); }
    return known;                        /* udev has seen the disk */
}
/* mounted file systems of the device's disk: their devices into out (space separated) */
static int mounts_of(struct hd *h, char *out, int sz)
{
    char m[600], dv[48]; FILE *pm; int n = 0, bl;
    out[0] = 0;
    if (!h->blk[0] || !(pm = fopen("/proc/mounts", "r"))) return 0;
    bl = snprintf(dv, sizeof dv, "/dev/%s", h->blk);
    while (fgets(m, sizeof m, pm))
        if (!strncmp(m, dv, bl)) {
            int l = strcspn(m, " ");
            if ((int)strlen(out) + l + 2 < sz) { strncat(out, m, l); strcat(out, " "); }
            n++;
        }
    fclose(pm);
    return n;
}
/* where device dev is mounted (/proc/mounts: \040 and the like decoded); 0 — nowhere */
static int mount_dir(const char *dev, char *out, int sz)
{
    char m[1200], d[600]; FILE *pm; int r = 0, i, k;
    if (!(pm = fopen("/proc/mounts", "r"))) return 0;
    while (!r && fgets(m, sizeof m, pm))
        if (sscanf(m, "%599s %599s", m + 600, d) == 2 && !strcmp(m + 600, dev)) {
            for (i = k = 0; d[i] && k < sz - 1; i++)
                if (d[i] == '\\' && d[i + 1] >= '0' && d[i + 1] <= '3' && d[i + 2] && d[i + 3]) {
                    out[k++] = (d[i + 1] - '0') * 64 + (d[i + 2] - '0') * 8 + (d[i + 3] - '0'); i += 3;
                } else out[k++] = d[i];
            out[k] = 0; r = 1;
        }
    fclose(pm);
    return r;
}
static int mounted(const char *sys)
{
    struct hd h; char o[600];
    memset(&h, 0, sizeof h); snprintf(h.sys, sizeof h.sys, "%s", sys); blkinfo(&h);
    return mounts_of(&h, o, sizeof o);
}
static int matches(const char *sys)
{
    char dir[300], vid[16], pid[16], ser[128], vp[40]; int i;
    if (!nspec) return 1;
    snprintf(dir, sizeof dir, SYS "/%s", sys);
    rdfile(dir, "idVendor", vid, sizeof vid); rdfile(dir, "idProduct", pid, sizeof pid);
    rdfile(dir, "serial", ser, sizeof ser); snprintf(vp, sizeof vp, "%s:%s", vid, pid);
    for (i = 0; i < nspec; i++)
        if (!strcasecmp(spec[i], vp) || !strcmp(spec[i], ser) || !strcmp(spec[i], sys)) return 1;
    return 0;
}
/* events for the window (-c), a line each: dev, del, path, act, drain, undrain, lost, busy, exit;
   "note KEY\tARG..." — a message the window shows in its language (srui.c, NOTES) */
static void event(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void event(const char *f, ...)
{
    va_list ap;
    if (!ctl) return;
    va_start(ap, f); vprintf(f, ap); va_end(ap); putchar('\n'); fflush(stdout);
}
static void hd_event(struct hd *h)
{
    event("dev %s %s %s %s %s %llu %s", h->sys, h->st == 2 ? "passed" : "host",
          !strncmp(h->blk, "sr", 2) ? "cd" : "disk", h->vp, h->serial[0] ? h->serial : "-", h->size, h->name);
}

/* the configuration descriptor as a DTU reports it: full speed (bulk/control max packet 64), no
   SuperSpeed companion descriptors */
static void conf_filter(struct dev *d, const unsigned char *c, int n)
{
    const unsigned char *p; unsigned char *o = d->cd;
    for (p = c; p + 2 <= c + n && p[0] >= 2 && p + p[0] <= c + n; p += p[0]) {
        if (p[1] == 0x30 || p[1] == 0x31) continue;
        if (o + p[0] > d->cd + sizeof d->cd) break;
        memcpy(o, p, p[0]);
        if (p[1] == 5 && p[0] >= 7 && (p[3] & 3) == 2 && le16(o + 4) > 64) { o[4] = 64; o[5] = 0; }
        o += p[0];
    }
    d->cdlen = o - d->cd;
    if (d->cdlen >= 4) { d->cd[2] = d->cdlen; d->cd[3] = d->cdlen >> 8; }
}

static void dev_free_host(struct dev *d)   /* the device (the folder) back to this host */
{
    int i;
    if (d->v) { vd_free(d->v); d->v = 0; return; }
    if (d->fd < 0) return;
    for (i = 0; i < d->nif; i++) {
        struct usbdevfs_ioctl ic; unsigned ifn = d->ifno[i];
        ioctl(d->fd, USBDEVFS_RELEASEINTERFACE, &ifn);
        ic.ifno = ifn; ic.ioctl_code = USBDEVFS_CONNECT; ic.data = 0;
        ioctl(d->fd, USBDEVFS_IOCTL, &ic);           /* back to the host driver */
    }
    close(d->fd); d->fd = -1;
}
static void dev_release(struct dev *d) { dev_free_host(d); d->used = 0; }

/* who else has the device node open (another srusb, a libusb program): its name, or "" */
static void node_holder(const char *node, char *who, int sz)
{
    DIR *pd = opendir("/proc"), *fd; struct dirent *e, *f; char p[300], l[300]; ssize_t k;
    *who = 0;
    if (!pd) return;
    while (!*who && (e = readdir(pd))) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9' || atoi(e->d_name) == getpid()) continue;
        snprintf(p, sizeof p, "/proc/%s/fd", e->d_name);
        if (!(fd = opendir(p))) continue;
        while ((f = readdir(fd))) {
            snprintf(p, sizeof p, "/proc/%s/fd/%s", e->d_name, f->d_name);
            if ((k = readlink(p, l, sizeof l - 1)) <= 0) continue;
            l[k] = 0;
            if (strcmp(l, node)) continue;
            snprintf(p, sizeof p, "/proc/%s", e->d_name);
            if (rdfile(p, "comm", l, sizeof l) <= 0) strcpy(l, "?");
            snprintf(who, sz, "%s, pid %s", l, e->d_name);
            break;
        }
        closedir(fd);
    }
    closedir(pd);
}
static int dev_add(const char *sys)
{
    char dir[300], v[64], node[64]; unsigned char raw[8192]; int i, fd, n, k;
    struct dev *d = 0;
    for (i = 0; i < NDEV; i++) if (!devs[i].used) { d = &devs[i]; break; }
    if (!d) { logm("%s: too many devices", sys); return -1; }
    snprintf(dir, sizeof dir, SYS "/%s", sys);
    if (rdfile(dir, "busnum", v, sizeof v) <= 0) return -1;
    n = atoi(v);
    if (rdfile(dir, "devnum", v, sizeof v) <= 0) return -1;
    snprintf(node, sizeof node, "/dev/bus/usb/%03d/%03d", n, atoi(v));
    if ((fd = open(node, O_RDWR)) < 0) {
        logm("%s: %s: %s", sys, node, strerror(errno));
        event("note nodev\t%s\t%s", node, strerror(errno));
        return -1;
    }
    /* descriptors: device (18) + the configurations, as the kernel caches them */
    n = read(fd, raw, sizeof raw);
    if (n < 18 + 9) { logm("%s: no descriptors", sys); close(fd); return -1; }
    memset(d, 0, sizeof *d);
    memcpy(d->dd, raw, 18); strcpy(d->sys, sys); d->fd = fd;
    rdfile(dir, "bConfigurationValue", v, sizeof v); d->conf = atoi(v);
    /* the active configuration */
    for (k = 18; k + 9 <= n && raw[k + 1] == 2; k += le16(raw + k + 2))
        if (raw[k + 5] == d->conf || k + le16(raw + k + 2) >= n) break;
    conf_filter(d, raw + k, n - k < (int)le16(raw + k + 2) ? n - k : (int)le16(raw + k + 2));
    rdfile(dir, "manufacturer", d->manuf, sizeof d->manuf); tok(d->manuf);
    rdfile(dir, "product", d->prod, sizeof d->prod); tok(d->prod);
    rdfile(dir, "serial", d->serial, sizeof d->serial); tok(d->serial);
    {   const unsigned char *p;
        for (p = d->cd; p + 9 <= d->cd + d->cdlen && p[0] >= 2; p += p[0])
            if (p[1] == 4 && p[3] == 0 && d->nif < 32) d->ifno[d->nif++] = p[2];
    }
    for (i = 0; i < d->nif; i++) {
        struct usbdevfs_ioctl ic; unsigned ifn = d->ifno[i];
        char ifd[400], drv[300]; ssize_t dl;
        /* claimed through usbfs by another program (another srusb on this host): not taken
           away — USBDEVFS_DISCONNECT would unbind it from under that program */
        snprintf(ifd, sizeof ifd, "%s:%d.%u/driver", dir, d->conf, ifn);
        if ((dl = readlink(ifd, drv, sizeof drv - 1)) > 0) {
            char *b, who[200];
            drv[dl] = 0; b = strrchr(drv, '/');
            if (!strcmp(b ? b + 1 : drv, "usbfs")) {
                node_holder(node, who, sizeof who);
                logm("%s: interface %u is used by another program (%s)", sys, ifn, *who ? who : "usbfs");
                event("busy %s %s", sys, *who ? who : "usbfs");
                d->nif = i; dev_release(d); d->used = 0; return -1;
            }
        }
        ic.ifno = ifn; ic.ioctl_code = USBDEVFS_DISCONNECT; ic.data = 0;
        ioctl(fd, USBDEVFS_IOCTL, &ic);              /* ENODATA: no driver bound */
        if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &ifn) < 0) {
            logm("%s: claim interface %d: %s", sys, ifn, strerror(errno));
            event("note claim\t%s\t%d\t%s", sys, ifn, strerror(errno));
            d->nif = i; dev_release(d); d->used = 0; return -1;
        }
    }
    /* the address on the DTU's hub: 2..127, free */
    for (k = 8; k < 128 && dev_by_n(k); k++) ;
    d->n = k; d->devid = devid++; d->used = 1; d->cl = -1;
    logm("%s: %04x:%04x %s %s serial %s -> terminal %s (addr 1.1.2.%d)", sys, le16(d->dd + 8),
         le16(d->dd + 10), d->manuf, d->prod, d->serial[0] ? d->serial : "-", SN, d->n);
    announce(d);
    return 0;
}
/* gone: unplugged from the terminal at once, back to this host */
static void dev_gone(struct dev *d, const char *why)
{
    logm("%s: %s (addr 1.1.2.%d)", d->sys, why, d->n);
    unannounce(d);                            /* the server ends its pipes itself */
    dev_release(d);
}
static struct hd *hd_find(const char *sys)
{
    int i;
    for (i = 0; i < nhd; i++) if (!strcmp(hds[i].sys, sys)) return &hds[i];
    return 0;
}
/* who keeps the file system at dir busy (fuser -m): "bash, less", or "" */
static void dir_users(const char *q, char *out, int sz)
{
    char cmd[1300], c[64], f[64]; FILE *pp; int pid, n = 0;
    out[0] = 0;
    snprintf(cmd, sizeof cmd, "fuser -m '%s' 2>/dev/null", q);
    if (!(pp = popen(cmd, "r"))) return;
    while (fscanf(pp, "%d", &pid) == 1) {
        snprintf(f, sizeof f, "/proc/%d", pid);
        if (pid == getpid() || rdfile(f, "comm", c, sizeof c) <= 0 || strstr(out, c)) continue;
        if ((int)(strlen(out) + strlen(c) + 3) < sz) { if (n++) strcat(out, ", "); strcat(out, c); }
    }
    pclose(pp);
}
/* pass to the terminal: unmount on this host first — gio (the file managers are told before and leave
   the folder; Thunar showed it empty after udisksctl), then udisksctl (the user's own mounts) */
static void hd_pass(struct hd *h)
{
    char ms[600], *p, cmd[1400], dir[600], q[1200], us[200];
    if (h->st == 2) return;
    blkinfo(h);
    if (mounts_of(h, ms, sizeof ms)) {
        for (p = strtok(ms, " "); p; p = strtok(0, " ")) {
            int i, k;
            if (mount_dir(p, dir, sizeof dir)) {
                for (i = k = 0; dir[i] && k < (int)sizeof q - 5; i++)     /* in '...': ' -> '\'' */
                    if (dir[i] == '\'') { memcpy(q + k, "'\\''", 4); k += 4; } else q[k++] = dir[i];
                q[k] = 0;
                /* busy (a shell in it, a file open): refused at once — gio would first tell the file
                   managers to leave the folder, though the unmount then fails */
                dir_users(q, us, sizeof us);
                if (us[0]) {
                    logm("%s: mounted on this host (%s), busy: %s - not passed", h->sys, dir, us);
                    event("note hostbusy\t%s\t%s\t%s", h->name, dir, us);
                    return;
                }
                snprintf(cmd, sizeof cmd, "gio mount -u '%s' >&2", q);
                logm("%s: unmount %s (%s) on this host: gio", h->sys, p, dir);
                if (!system(cmd) && !mount_dir(p, dir, sizeof dir)) continue;
            }
            snprintf(cmd, sizeof cmd, "udisksctl unmount --no-user-interaction -b %s >&2", p);
            logm("%s: unmount %s on this host: udisksctl", h->sys, p);
            if (system(cmd)) logm("%s: udisksctl unmount %s failed", h->sys, p);
        }
        if (mounts_of(h, ms, sizeof ms)) {
            char ds[600] = "";
            for (p = strtok(ms, " "); p; p = strtok(0, " "))
                if (strlen(ds) + 2 < sizeof ds) {
                    if (ds[0]) strcat(ds, ", ");
                    strncat(ds, mount_dir(p, dir, sizeof dir) ? dir : p, sizeof ds - strlen(ds) - 1);
                }
            logm("%s: mounted on this host (%s), not passed", h->sys, ds);
            event("note hostmount\t%s\t%s", h->name, ds);
            return;
        }
    }
    if (dev_add(h->sys) == 0) { h->st = 2; hd_event(h); }
}
static void hd_release(struct hd *h, const char *why)
{
    int j;
    for (j = 0; j < NDEV; j++) if (devs[j].used && !strcmp(devs[j].sys, h->sys)) dev_gone(&devs[j], why);
    if (h->st == 2) h->st = 1;
}
#endif
#include "vdisk.c"
#include "srser.c"
/* Given back while the session may still write. pcfs on the server writes later (the copy is
   "done" while the data is still in its page cache); the drive gone then — its pageout thread
   loops for ever in pcfs_putapage (the write fails, the page is dirty again), holds the file
   system: umount, fsflush, every USB event of the server hang, reboot does not finish (test server,
   2026-10-23). So the drive leaves the session only after DRAIN_QUIET s without a transfer
   (the server's storage service syncs its rmdisk mounts every 2 s while mounted):
   - given back in the window: works on meanwhile (drain_t; the window shows it as busy);
   - pulled out of this host meanwhile: srusb itself answers as the drive (sink): writes are
     "done" and thrown away, reads fail "medium not present" — the server's data were lost with
     the drive anyway, the server stays alive; how much — in the window. */
#define DRAIN_QUIET 5.0
static void dev_drain(struct dev *d)
{
    if (d->drain_t) return;
    d->drain_t = dnow(); d->lost_t = 0;
    logm("%s: given back once the session has not written for %.0f s", d->sys, DRAIN_QUIET);
    event("drain %s", d->sys);
}
static void dev_unplugged(struct dev *d)
{
    dev_free_host(d);                        /* the device node is gone */
    d->sink = 1; d->sst = 0; d->sunk = 0;
    if (!d->drain_t) d->drain_t = dnow();
    d->io_t = dnow(); d->lost_t = 0;
    logm("%s: unplugged while in the session: its writes are taken and thrown away until it is quiet", d->sys);
}
static void drain_finish(struct dev *d)
{
    struct hd *h = d->v ? 0 : hd_find(d->sys);
    if (d->sink && d->sunk) {
        logm("%s: %llu bytes the session wrote after the drive was pulled out are lost", d->sys, d->sunk);
        event("lost %s %llu", d->sys, d->sunk);
    }
    if (d->v) { vd_release(d, "released"); return; }
    dev_gone(d, d->sink ? "unplugged" : "released");
    if (h && h->st == 2) { h->st = 1; hd_event(h); }
}
static void drain_check(void)
{
    int i; double t = dnow();
    for (i = 0; i < NDEV; i++)
        if (devs[i].used && devs[i].drain_t && t - devs[i].io_t >= DRAIN_QUIET && t - devs[i].drain_t >= 0.5)
            drain_finish(&devs[i]);
}


#ifndef _WIN32
static void scan(int first)
{
    DIR *dd = opendir(SYS); struct dirent *e; char present[256][64]; int np = 0, i, j; time_t t = time(0);
    if (!dd) return;
    while ((e = readdir(dd))) {
        const char *s = e->d_name; struct hd *h;
        if (s[0] == '.' || strchr(s, ':') || !strncmp(s, "usb", 3) || np >= 256) continue;
        strcpy(present[np++], s);
        if (hd_find(s) || nhd >= 64) continue;
        h = &hds[nhd++]; memset(h, 0, sizeof *h);
        snprintf(h->sys, sizeof h->sys, "%s", s); h->t = t; h->first = first;
        if (!(h->storage = is_storage(s))) continue;
        {   char dir[300], vid[16], pid[16], m[128], pr[128];
            snprintf(dir, sizeof dir, SYS "/%s", s);
            rdfile(dir, "idVendor", vid, sizeof vid); rdfile(dir, "idProduct", pid, sizeof pid);
            snprintf(h->vp, sizeof h->vp, "%s:%s", vid, pid);
            rdfile(dir, "serial", h->serial, sizeof h->serial); tok(h->serial);
            rdfile(dir, "manufacturer", m, sizeof m); rdfile(dir, "product", pr, sizeof pr);
            snprintf(h->name, sizeof h->name, "%s%s%s", m, m[0] && pr[0] ? " " : "", pr);
            if (!h->name[0]) strcpy(h->name, h->vp);
            tok(h->name);
        }
    }
    closedir(dd);
    for (i = 0; i < nhd; i++) {
        struct hd *h = &hds[i];
        for (j = 0; j < np && strcmp(h->sys, present[j]); j++) ;
        if (j == np) {                                         /* unplugged */
            if (h->storage) {
                for (j = 0; j < NDEV; j++)
                    if (devs[j].used && !devs[j].v && !strcmp(devs[j].sys, h->sys)) {
                        if (sinkp) dev_unplugged(&devs[j]);
                        else dev_gone(&devs[j], "unplugged");
                    }
                event("del %s", h->sys);
            }
            hds[i--] = hds[--nhd]; continue;
        }
        /* just plugged: wait for its disk (size, label) up to 4 s, then list it */
        if (!h->storage || h->st) continue;
        if (!(blkinfo(h) > 0 || t - h->t >= 4 || (h->first && t - h->t >= 0))) continue;
        h->st = 1; hd_event(h);
        if (!matches(h->sys)) continue;
        if (h->first ? all || nspec : autop) hd_pass(h);
        else if (h->first) logm("%s: present at start, not passed (-a, -d)", h->sys);
    }
}
#endif
/* the server stopped serving a device (its connection closed, none came back): the session ended,
   the server will not mount it for the next one — give it back (a DTU user would plug it in again) */
static void lost_check(void)
{
    int i; struct timeval tv; double t;
    gettimeofday(&tv, 0); t = tv.tv_sec + tv.tv_usec / 1e6;
    for (i = 0; i < NDEV; i++) {
        struct dev *d = &devs[i]; struct hd *h;
        if (!d->used || d->drain_t || !d->lost_t || t < d->lost_t) continue;
        d->lost_t = 0;
        if (d->cl >= 0) continue;                              /* served again */
        logm("%s: the server does not serve it any more (the session ended?): given back", d->sys);
        event("note notserved\t%s", d->v ? d->v->path : d->sys);
        if (d->v) vd_release(d, "not served");
        else if ((h = hd_find(d->sys))) { hd_release(h, "not served"); hd_event(h); }
        else dev_gone(d, "not served");
    }
}
/* commands of the window (-c): pass SYS, release SYS, auto 0|1, sink 0|1, dir PATH, serial SPEC, unplug SYS (tests) */
static void command(char *l)
{
    char c[16], sys[64]; struct hd *h; int i;
    if (!strncmp(l, "dir ", 4)) { vd_add(l + 4); return; }
    if (!strncmp(l, "serial ", 7)) { ser_switch(l + 7); return; }
    if (sscanf(l, "%15s %63s", c, sys) < 2) return;
    if (!strcmp(c, "auto")) { autop = atoi(sys); return; }
    if (!strcmp(c, "sink")) { sinkp = atoi(sys); return; }
    if (!strcmp(c, "replug")) { vd_replug = atoi(sys); return; }
    if (!strcmp(c, "unplug")) {                              /* tests: as if pulled out of this host */
        for (i = 0; i < NDEV; i++)
            if (devs[i].used && !devs[i].sink && !strcmp(devs[i].sys, sys)) {
                if (sinkp) dev_unplugged(&devs[i]); else dev_gone(&devs[i], "unplugged");
                event("del %s", sys);
            }
        return;
    }
    for (i = 0; i < NDEV; i++)
        if (devs[i].used && devs[i].v && !strcmp(devs[i].sys, sys)) {
            if (!strcmp(c, "release")) dev_drain(&devs[i]);
            return;
        }
    if (!(h = hd_find(sys)) || !h->storage || !h->st) { event("note nosuch\t%s", sys); return; }
    if (!strcmp(c, "pass")) {
        for (i = 0; i < NDEV; i++)                           /* passed again while draining: stays */
            if (devs[i].used && devs[i].drain_t && !devs[i].sink && !strcmp(devs[i].sys, sys)) {
                devs[i].drain_t = 0; logm("%s: stays in the session", sys); event("undrain %s", sys); return;
            }
        hd_pass(h);
    }
    else if (!strcmp(c, "release") && h->st == 2) {
        for (i = 0; i < NDEV; i++) if (devs[i].used && !strcmp(devs[i].sys, sys)) dev_drain(&devs[i]);
    }
}

/* ---------- TCP 7777: utstoraged ---------- */
static void csend(struct cl *c, unsigned char *m, int n)
{
    int w, o = 0;
    while (o < n) {
        if ((w = sk_write(c->fd, m + o, n - o)) < 0) { if (errno == EINTR) continue; return; }
        o += w;
    }
}
#ifndef _WIN32
static unsigned long err_status(int e)
{
    return e == EPIPE ? E_STALL : e == ENODEV || e == ESHUTDOWN || e == ENOENT ? E_GONE : E_FAIL;
}
#endif
static int test_delay;                     /* SRUSB_TEST_DELAY=MS: a folder answers bulk transfers late (tests) */
/* the drive pulled out while draining: Bulk-Only by srusb itself. CBW -> data -> CSW; WRITE,
   SYNCHRONIZE CACHE, TEST UNIT READY, PREVENT/ALLOW — passed (the data thrown away); the rest —
   failed, data in — zeros, REQUEST SENSE — NOT READY / MEDIUM NOT PRESENT (02/3a/00) */
static unsigned long sink_msg(struct dev *d, int op, unsigned char *m, int n, int len, unsigned char *o, int *hl, int *dl)
{
    if (op == 0x87) {                                        /* bulk out: a CBW or data */
        int k = n - 16 < len ? n - 16 : len; unsigned char *b = m + 16;
        if (d->sst == 0 && k == 31 && le32(b) == 0x43425355UL) {
            unsigned dlen = le32(b + 8), c = b[15];
            d->stag = le32(b + 4); d->sleft = dlen; d->sop = c;
            d->sstat = c == 0x2a || c == 0x0a || c == 0xaa || c == 0x35 || c == 0x00 || c == 0x1e || c == 0x03 ? 0 : 1;
            d->sst = dlen == 0 ? 3 : b[12] & 0x80 ? 1 : 2;
        } else if (d->sst == 2) {
            d->sunk += k; d->sleft = d->sleft > (unsigned)k ? d->sleft - k : 0;
            if (!d->sleft) d->sst = 3;
        } else return E_STALL;
        return k;
    }
    if (op == 0x96) {                                        /* bulk in: data or the CSW */
        if (d->sst == 1) {
            int k = (unsigned)len < d->sleft ? len : (int)d->sleft;
            memset(o + 16, 0, k);
            if (d->sop == 0x03 && k >= 13) { o[16] = 0x70; o[18] = 0x02; o[23] = 10; o[28] = 0x3a; }
            d->sleft -= k; if (!d->sleft) d->sst = 3;
            *dl = k; return k;
        }
        if (d->sst == 3 && len >= 13) {
            unsigned char *c = o + 16;
            c[0] = 'U'; c[1] = 'S'; c[2] = 'B'; c[3] = 'S';
            c[4] = d->stag; c[5] = d->stag >> 8; c[6] = d->stag >> 16; c[7] = d->stag >> 24;
            c[8] = c[9] = c[10] = c[11] = 0; c[12] = d->sstat; d->sst = 0;
            *dl = 13; return 13;
        }
        return E_STALL;
    }
    if (op == 0xb4 && n >= 24) {                             /* control: done; IN — zeros */
        unsigned wl = le16(m + 22);
        memcpy(o + 16, m + 16, 8); *hl = 24;
        if (m[16] & 0x80) { if (wl > 64) wl = 64; memset(o + 24, 0, wl); *dl = wl; return wl; }
        if (m[16] == 0x21 && m[17] == 0xff) d->sst = 0;      /* Bulk-Only reset */
        return 0;
    }
    if (op == 0x61 || op == 0x62 || op == 0x36) return 0;
    return E_FAIL;
}
static void message(struct cl *c, unsigned char *m, int n)
{
    static unsigned char o[70000];
    int op = g16(m + 4), len = g16(m + 6), r = 0, hl = 16, dl = 0;
    struct dev *d = dev_by_n(m[8]); unsigned char ep = m[9];
    unsigned long st;
    if (op == 0x34) { csend(c, m, n < 16 ? n : 16); return; }       /* heartbeat: echo */
    if (op >= 0x1001 && op <= 0x1004) { ser_message(c, m, n); return; }   /* the serial port */
    memcpy(o, m, 16);
    if (d) { struct timeval tv; gettimeofday(&tv, 0); d->io_t = tv.tv_sec + tv.tv_usec / 1e6; }
    if (d && d->v) d->v->waiting = 0;                                 /* the server uses the folder */
    if (d) { d->cl = c - cls; d->lost_t = 0; }
    if (test_delay && (!d || d->v || d->sink) && (op == 0x87 || op == 0x96)) usleep(test_delay * 1000);
    if (!d) st = E_GONE;
    else if (d->sink) st = sink_msg(d, op, m, n, len, o, &hl, &dl);
    else if (d->v && op == 0xb4 && n >= 24) {                         /* a folder (vdisk.c) */
        memcpy(o + 16, m + 16, 8); hl = 24;
        st = vd_control(d, m + 16, m + 24, o + 24, &dl);
    }
    else if (d->v && op == 0x87) st = vd_bulk_out(d->v, m + 16, n - 16 < len ? n - 16 : len);
    else if (d->v && op == 0x96) st = vd_bulk_in(d->v, o + 16, len > (int)sizeof o - 16 ? (int)sizeof o - 16 : len, &dl);
    else if (op == 0x61 || op == 0x62 || op == 0x36) {                /* open/close pipe, release */
        st = 0;
        if (op == 0x36) d->owner[0] = 0;
    }
#ifdef _WIN32
    else if (d->w && op == 0xb4 && n >= 24) {                         /* a drive passed through (srusbw.c) */
        memcpy(o + 16, m + 16, 8); hl = 24;
        st = wd_control(d, m + 16, o + 24, &dl);
    }
    else if (d->w && op == 0x87) st = wd_bulk_out(d->w, m + 16, n - 16 < len ? n - 16 : len);
    else if (d->w && op == 0x96) st = wd_bulk_in(d->w, o + 16, len > (int)sizeof o - 16 ? (int)sizeof o - 16 : len, &dl);
#else
    else if (op == 0xb4 && n >= 24) {                                  /* control */
        unsigned char *s = m + 16; unsigned rt = s[0], rq = s[1], wv = le16(s + 2), wi = le16(s + 4),
                 wl = le16(s + 6);
        memcpy(o + 16, s, 8); hl = 24;
        if (rt == 0 && rq == 9) {                     /* SET_CONFIGURATION: the host has set it */
            if (wv != (unsigned)d->conf) {
                unsigned cv = wv;
                r = ioctl(d->fd, USBDEVFS_SETCONFIGURATION, &cv);
            }
            if (r >= 0) {
                d->conf = wv;
                if (d->owner[0]) dev_owner_line(d, "0");
            }
        } else if (rt == 1 && rq == 11) {             /* SET_INTERFACE */
            struct usbdevfs_setinterface si; si.interface = wi; si.altsetting = wv;
            r = ioctl(d->fd, USBDEVFS_SETINTERFACE, &si);
        } else if (rt == 2 && rq == 1 && wv == 0) {   /* CLEAR_FEATURE(ENDPOINT_HALT) */
            unsigned e = wi & 0xff;
            r = ioctl(d->fd, USBDEVFS_CLEAR_HALT, &e);
        } else {
            struct usbdevfs_ctrltransfer ct;
            if (!(rt & 0x80)) memcpy(o + 24, m + 24, n - 24 < (int)wl ? n - 24 : (int)wl);
            ct.bRequestType = rt; ct.bRequest = rq; ct.wValue = wv; ct.wIndex = wi;
            ct.wLength = wl > sizeof o - 24 ? sizeof o - 24 : wl; ct.timeout = CTL_TMO; ct.data = o + 24;
            r = ioctl(d->fd, USBDEVFS_CONTROL, &ct);
            if (r > 0 && (rt & 0x80)) dl = r;
        }
        st = r < 0 ? err_status(errno) : (unsigned long)r;
    }
    else if (op == 0x87) {                                             /* bulk out */
        struct usbdevfs_bulktransfer bt;
        bt.ep = ep; bt.len = n - 16 < len ? n - 16 : len; bt.timeout = BULK_TMO; bt.data = m + 16;
        r = ioctl(d->fd, USBDEVFS_BULK, &bt);
        st = r < 0 ? err_status(errno) : (unsigned long)r;
    }
    else if (op == 0x96) {                                             /* bulk in */
        struct usbdevfs_bulktransfer bt;
        bt.ep = ep; bt.len = len; bt.timeout = BULK_TMO; bt.data = o + 16;
        r = ioctl(d->fd, USBDEVFS_BULK, &bt);
        st = r < 0 ? err_status(errno) : (unsigned long)r;
        if (r > 0) dl = r;
    }
#endif
    else st = E_FAIL;                                                  /* interrupt (0x42) etc. */
    if (verbose || (st & 0x80000000UL && st != E_STALL))
        logm("7777< op %02x len %d dev %d ep %02x -> %s%lx %s", op, len, m[8], ep,
             st & 0x80000000UL ? "error " : "", st, r < 0 ? strerror(errno) : "");
    (void)r;
    p16(o + 2, hl + dl); p32(o + 12, st);
    csend(c, o, hl + dl);
}
static void cl_read(struct cl *c)
{
    int n = sk_read(c->fd, c->b + c->n, sizeof c->b - c->n), ml;
    if (n <= 0) {
        int i;
        logm("7777: server closed a connection"); sk_close(c->fd); c->fd = -1;
        if (c - cls == ser_cl) ser_closed();
        /* the devices it served: if no connection comes back for them (the session ended — the
           server does not mount them for the next one), they are given back */
        for (i = 0; i < NDEV; i++)
            if (devs[i].used && !devs[i].hidden && devs[i].cl == c - cls) {
                struct timeval tv; gettimeofday(&tv, 0);
                devs[i].cl = -1; devs[i].lost_t = tv.tv_sec + tv.tv_usec / 1e6 + 3;
            }
        return;
    }
    c->n += n;
    while (c->n >= 4) {
        if (c->b[0] != 'U' || c->b[1] != 'T') {
            logm("7777: bad message %02x%02x, connection closed", c->b[0], c->b[1]);
            sk_close(c->fd); c->fd = -1; return;
        }
        if ((ml = g16(c->b + 2)) < 16) ml = 16;
        if (c->n < ml) break;
        message(c, c->b, ml);
        c->n -= ml; memmove(c->b, c->b + ml, c->n);
    }
}

static void on_sig(int s) { quit = s; }

#ifndef _WIN32
static void list(void)
{
    DIR *dd = opendir(SYS); struct dirent *e; char dir[300], v[5][128];
    if (!dd) return;
    while ((e = readdir(dd))) {
        if (e->d_name[0] == '.' || strchr(e->d_name, ':') || !is_storage(e->d_name)) continue;
        snprintf(dir, sizeof dir, SYS "/%s", e->d_name);
        rdfile(dir, "idVendor", v[0], 128); rdfile(dir, "idProduct", v[1], 128);
        rdfile(dir, "manufacturer", v[2], 128); rdfile(dir, "product", v[3], 128);
        rdfile(dir, "serial", v[4], 128);
        printf("%-8s %s:%s  %s %s  serial %s%s\n", e->d_name, v[0], v[1], v[2], v[3],
               v[4][0] ? v[4] : "-", mounted(e->d_name) ? "  (mounted)" : "");
    }
    closedir(dd);
}
#endif

int main(int argc, char **argv)
{
    int c, i, one = 1; struct sockaddr_in a; time_t last_try = 0, last_beat = 0;
    char cb[1024]; int cn = 0, nf = 0; char *fdirs[8];
#ifdef _WIN32
    int cport = 0; WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    if (argc == 4 && !strcmp(argv[1], "-T")) return vd_test_dump(argv[2], argv[3]);
#ifndef _WIN32
    if (argc == 4 && !strcmp(argv[1], "-S")) return vd_test_sync(argv[2], argv[3]);
#endif
    while ((c = getopt(argc, argv, "n:p:ad:lvcf:s:C:L:")) != -1) {
        if (c == 'n') strncpy(SN, optarg, sizeof SN - 1);
        else if (c == 'p') port = atoi(optarg);
        else if (c == 'a') all = 1;
        else if (c == 'd' && nspec < 16) spec[nspec++] = optarg;
        else if (c == 'l') { list(); return 0; }
        else if (c == 'v') verbose = 1;
        else if (c == 'c') ctl = 1;
        else if (c == 'f' && nf < 8) fdirs[nf++] = optarg;
        else if (c == 's') ser_dev = optarg;
#ifdef _WIN32
        else if (c == 'C') cport = atoi(optarg);          /* the window: 127.0.0.1:PORT instead of stdin/stdout */
        else if (c == 'L') {                              /* the log: appended to the file (srusb elevated has no stderr) */
            int fd = open(optarg, O_WRONLY | O_CREAT | O_APPEND);
            if (fd >= 0) { _dup2(fd, 2); close(fd); }
        }
#endif
        else optind = argc;
    }
    if (optind >= argc) {
        fprintf(stderr, "usage: srusb [-n SN] [-p PORT] [-a] [-d VID:PID|SERIAL|BUS-PORT]... [-f DIR]... [-s DEV|pty[:LINK]] [-v] [-c] SERVER\n"
                        "       srusb -l | -T DIR IMG | -S DIR IMG\n");
        return 2;
    }
    server = argv[optind]; t0 = time(0);
#ifdef _WIN32
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
    if (ctl && cport && ctl_connect(cport) < 0) { fprintf(stderr, "srusb: the window at 127.0.0.1:%d: no connection\n", cport); return 1; }
#else
    signal(SIGPIPE, SIG_IGN); signal(SIGINT, on_sig); signal(SIGTERM, on_sig); signal(SIGHUP, on_sig);
#endif
    if (getenv("SRUSB_TEST_DELAY")) test_delay = atoi(getenv("SRUSB_TEST_DELAY"));
    if (getenv("SRUSB_VERBOSE") && *getenv("SRUSB_VERBOSE") == '1') verbose = 1;   /* run by the window: -v */
    for (i = 0; i < NCL; i++) cls[i].fd = -1;
    if ((lsn = socket(AF_INET, SOCK_STREAM, 0)) < 0) { perror("socket"); return 1; }
#ifndef _WIN32
    setsockopt(lsn, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);       /* Windows: another program could take it then */
#endif
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(port);
    if (bind(lsn, (struct sockaddr *)&a, sizeof a) < 0 || listen(lsn, 4) < 0) {
        fprintf(stderr, "srusb: port %d: %s\n", port, strerror(errno)); return 1;
    }
    scan(1);
    ser_init();
    for (i = 0; i < nf; i++) vd_add(fdirs[i]);
    while (!quit) {
        struct pollfd pf[4 + NCL]; int np = 0; time_t t = time(0);
        if (dm < 0 && t - last_try >= 5) { last_try = t; dm_connect(); }
        if (dm >= 0 && t - last_beat >= 20) {
            char l[40]; last_beat = t; sprintf(l, "beat t=%x\n", tsec()); dmsend(l);
        }
        pf[np].fd = lsn; pf[np++].events = POLLIN;
        pf[np].fd = dm; pf[np++].events = POLLIN;
        for (i = 0; i < NCL; i++) { pf[np].fd = cls[i].fd; pf[np++].events = POLLIN; }
#ifdef _WIN32
        pf[np].fd = ctl ? ctl_fd : INVALID_SOCKET; pf[np++].events = POLLIN;
#else
        pf[np].fd = ctl ? 0 : -1; pf[np++].events = POLLIN;
#endif
        /* the serial port; a pty or TCP not open on the server: read to throw away (ser_input) */
        pf[np].fd = ser_cl >= 0 ? (ser_rd || ser_qn ? ser_fd : -1) : SER_VIRT ? ser_fd : -1;
        pf[np++].events = (ser_rd || ser_cl < 0 ? POLLIN : 0) | (ser_qn ? POLLOUT : 0);
#ifdef _WIN32
        if (poll(pf, np, ser_h != INVALID_HANDLE_VALUE ? 20 : 300) < 0 && errno != EINTR) { perror("poll"); break; }
        if (ser_h != INVALID_HANDLE_VALUE) {                   /* a COM port, a pipe: looked at every 20 ms */
            if (ser_rd || ser_cl < 0) ser_input();
            if (ser_qn || ser_na) ser_flush_out();
        }
        if (pf[3 + NCL].revents & (POLLHUP | POLLERR)) ser_input();   /* TCP closed by the other end: WSAPoll says HUP, not IN */
#else
        if (poll(pf, np, 300) < 0 && errno != EINTR) { perror("poll"); break; }
#endif
        if (pf[3 + NCL].revents & POLLIN) ser_input();
        if (pf[3 + NCL].revents & POLLOUT || ser_na) ser_flush_out();      /* also a pty draining */
        ser_tick();
        if (pf[2 + NCL].revents & (POLLIN | POLLHUP)) {        /* -c: commands of the window */
#ifdef _WIN32
            int n = recv(ctl_fd, cb + cn, sizeof cb - 1 - cn, 0); char *nl;
#else
            int n = read(0, cb + cn, sizeof cb - 1 - cn); char *nl;
#endif
            if (n <= 0) break;                                 /* the window is gone */
            cn += n;
            while ((nl = memchr(cb, '\n', cn))) { *nl = 0; command(cb); cn -= nl + 1 - cb; memmove(cb, nl + 1, cn); }
            if (cn == sizeof cb - 1) cn = 0;
        }
        if (pf[0].revents & POLLIN) {
            socklen_t al = sizeof a; int fd = accept(lsn, (struct sockaddr *)&a, &al);
            for (i = 0; fd >= 0 && i < NCL && cls[i].fd >= 0; i++) ;
            if (fd >= 0 && i == NCL) { logm("7777: too many connections"); sk_close(fd); }
            else if (fd >= 0) {
                setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
                cls[i].fd = fd; cls[i].n = 0;
                logm("7777: connection from %s:%d", inet_ntoa(a.sin_addr), ntohs(a.sin_port));
            }
        }
        if (dm >= 0 && pf[1].revents & (POLLIN | POLLHUP | POLLERR)) dm_read();
        for (i = 0; i < NCL; i++)
            if (cls[i].fd >= 0 && pf[2 + i].revents & (POLLIN | POLLHUP | POLLERR)) cl_read(&cls[i]);
        scan(0);
        vd_ticks();
        lost_check();
        drain_check();
    }
    logm("exit (signal %d): devices given back", quit);
    if (ser_link[0]) unlink(ser_link);
    event("exit");                       /* srclient: what is passed now is to be passed again */
    for (i = 0; i < NDEV; i++)
        if (devs[i].used && devs[i].v) vd_release(&devs[i], "released");
        else if (devs[i].used) dev_gone(&devs[i], "released");
    return 0;
}
