/*
 * srui.c — the application window of srclient (included by srclient.c; not with -DNO_UI):
 * a menu bar, a status bar, popup menus, tooltips and small dialogs, drawn with Xft. Not shown
 * with -K (kiosk: full screen, a terminal of its own) and in full screen (Ctrl+Alt+Shift+M: the
 * menu). Design notes and decisions: docs/srss-client/ui.md.
 *   Menus: DTU (servers, another server, reconnect, exit), Keyboard (type the clipboard, layout
 *   sync), USB drives (the drives of this host: pass to the session / give back), Cards (virtual
 *   cards, card readers of this host, create, delete), RS-232 (the serial port of the terminal: off,
 *   a port of this host, one added by hand — a path or a pseudo-terminal), View (full screen, resolution).
 *   Shortcuts: Keyboard -> Shortcuts… — a window to set one per item (srclient.conf key.ID=…).
 *   Status bar: the server (click: servers, hover: its announcement), the resolution, a message,
 *   the drives icon (click: the drives, hover: their details), the card (click: cards, hover).
 *   USB: srusb -c as a child (stdin: commands, stdout: events). Servers: the SRSS announcements
 *   on 224.101.101.101:7009. Cards: ~/.config/srclient/cards.tsv (TYPE.ID <tab> NAME).
 *   -M: mock — the same window with made-up servers, drives, readers, cards; no network.
 *   Text: English in the code (_(), N_()), translations — po/LANG.po built to .mo (srclient-launch.sh,
 *   msgfmt) and read here; the language — of the locale or chosen in the ? menu (srclient.conf lang=).
 */
#include <X11/Xft/Xft.h>
#ifndef X_HAVE_UTF8_STRING               /* X11R6.4 (Solaris 10 /usr/openwin): no Xutf8*; Xmb* — in the
                                            codeset of the locale, the same in a UTF-8 one */
#define Xutf8TextListToTextProperty XmbTextListToTextProperty
#define Xutf8SetWMProperties XmbSetWMProperties
#define Xutf8LookupString XmbLookupString
#endif
#include <sys/wait.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <time.h>
#include <net/if.h>
#include <glob.h>
#include <dirent.h>
#include <ctype.h>

static int ui;                              /* menu and status bar shown (not -K, not full screen) */
/* ---------- translations: po/LANG.po -> LOCALEDIR/LANG/LC_MESSAGES/srclient.mo (msgfmt; the launcher
   builds them into build/srss-client/share/locale). LOCALEDIR: $SR_LOCALEDIR, else BINDIR/../share/locale,
   else BINDIR/locale. The .mo is read here (its originals are sorted: binary search), no libintl —
   the language changes at once and the code builds anywhere. _() — the text in the window's
   language, N_() — marks a text translated where it is shown ---------- */
#define N_(s) s
#define _(s) tr(s)
static char *mo; static unsigned mo_n, mo_o, mo_t; static int mo_sw;   /* the catalog shown; byte order */
static char lang_env[16];                   /* the language of the locale ("" — C, POSIX) */
static char lang_set[16];                   /* chosen in the menu (srclient.conf lang=), "" — as the locale */
static int ru;                              /* the language shown is Russian: decimal comma, the DTU codes page */
static char locdir[600];
struct lng { char code[16], name[64]; };
static struct lng lngs[16]; static int nlng; /* the catalogs found (the menu) */
static unsigned mo_u32(const char *m, unsigned o, int sw)
{
    unsigned v; memcpy(&v, m + o, 4);
    return sw ? (v >> 24) | (v >> 8 & 0xff00) | (v << 8 & 0xff0000) | (v << 24) : v;
}
/* the catalog of language CODE (malloc'ed; 0 — none or broken): every string inside the file and
   ending with NUL — a broken file is not read past its end */
static char *mo_read(const char *code, unsigned *n, unsigned *o, unsigned *t, int *sw)
{
    char p[700]; FILE *f; long sz; char *m; unsigned i;
    if (!code[0] || !locdir[0]) return 0;
    snprintf(p, sizeof p, "%s/%s/LC_MESSAGES/srclient.mo", locdir, code);
    if (!(f = fopen(p, "rb"))) return 0;
    fseek(f, 0, SEEK_END); sz = ftell(f); rewind(f);
    if (sz < 28 || sz > 4 << 20 || !(m = malloc(sz + 1))) { fclose(f); return 0; }
    if (fread(m, 1, sz, f) != (size_t)sz) { fclose(f); free(m); return 0; }
    fclose(f);
    if (mo_u32(m, 0, 0) == 0x950412deU) *sw = 0; else if (mo_u32(m, 0, 1) == 0x950412deU) *sw = 1;
    else { free(m); return 0; }
    *n = mo_u32(m, 8, *sw); *o = mo_u32(m, 12, *sw); *t = mo_u32(m, 16, *sw);
    if (*n > 100000 || *o > sz || *t > sz || *n * 8 > sz - *o || *n * 8 > sz - *t) { free(m); return 0; }
    for (i = 0; i < *n * 2; i++) {
        unsigned b = i < *n ? *o + i * 8 : *t + (i - *n) * 8, l = mo_u32(m, b, *sw), off = mo_u32(m, b + 4, *sw);
        if (off >= sz || l >= sz - off || m[off + l]) { free(m); return 0; }
    }
    return m;
}
static const char *tr(const char *s)
{
    unsigned lo = 0, hi = mo_n, k; int c;
    if (!mo) return s;
    while (lo < hi) {
        k = (lo + hi) / 2;
        if (!(c = strcmp(s, mo + mo_u32(mo, mo_o + k * 8 + 4, mo_sw)))) return mo + mo_u32(mo, mo_t + k * 8 + 4, mo_sw);
        if (c < 0) hi = k; else lo = k + 1;
    }
    return s;
}
/* a header field of a catalog (the translation of ""): X-Native-Language — its name in the menu */
static void mo_field(const char *m, unsigned n, unsigned o, unsigned t, int sw, const char *k, char *v, int vs)
{
    const char *h, *e; int kl = strlen(k);
    v[0] = 0;
    if (!n || mo_u32(m, o, sw)) return;              /* entry 0: the empty msgid */
    for (h = m + mo_u32(m, t + 4, sw); *h; h = e + (*e == '\n')) {
        e = strchr(h, '\n'); if (!e) e = h + strlen(h);
        if (!strncmp(h, k, kl) && h[kl] == ':') { snprintf(v, vs, "%.*s", (int)(e - h - kl - 1), h + kl + 1); break; }
    }
    while (*v == ' ') memmove(v, v + 1, strlen(v));
}
static void lang_scan(const char *a0)        /* LOCALEDIR, the catalogs in it */
{
    char d[600], p[700], *s; const char *e = getenv("SR_LOCALEDIR"); DIR *dd; struct dirent *de; struct stat st;
    snprintf(d, sizeof d, "%s", a0 ? a0 : "");
    if ((s = strrchr(d, '/'))) *s = 0; else strcpy(d, ".");
    if (e && *e) snprintf(locdir, sizeof locdir, "%s", e);
    else {
        snprintf(locdir, sizeof locdir, "%s/../share/locale", d);
        if (stat(locdir, &st)) snprintf(locdir, sizeof locdir, "%s/locale", d);
    }
    nlng = 0;
    if (!(dd = opendir(locdir))) return;
    while ((de = readdir(dd)) && nlng < 16) {
        unsigned n, o, t; int sw; char *m;
        if (de->d_name[0] == '.' || strlen(de->d_name) >= sizeof lngs[0].code) continue;
        snprintf(p, sizeof p, "%s", de->d_name);
        if (!(m = mo_read(p, &n, &o, &t, &sw))) continue;
        snprintf(lngs[nlng].code, sizeof lngs[0].code, "%s", p);
        mo_field(m, n, o, t, sw, "X-Native-Language", lngs[nlng].name, sizeof lngs[0].name);
        if (!lngs[nlng].name[0]) snprintf(lngs[nlng].name, sizeof lngs[0].name, "%s", p);
        free(m); nlng++;
    }
    closedir(dd);
}
static void lang_apply(void)                 /* the catalog of the chosen language, or of the locale */
{
    const char *c = lang_set[0] ? lang_set : lang_env;
    free(mo); mo = 0;
    if (strcmp(c, "en")) mo = mo_read(c, &mo_n, &mo_o, &mo_t, &mo_sw);
    ru = mo && !strncmp(c, "ru", 2);
}
static const char *lang_name(const char *code)
{
    int i;
    for (i = 0; i < nlng; i++) if (!strcmp(lngs[i].code, code)) return lngs[i].name;
    return "English";
}
static XftFont *uf, *ufs; static int fa, fh, fsa, fsh;   /* font, small font: ascent, height */
static int MH, SH, IH;                      /* menu bar, status bar, menu item heights */
static int tw, th;                          /* size of the application window */
static XftDraw *tdraw;
static XftColor c_text, c_dim, c_hl, c_msg, c_white, c_err;
static GC ugc;
static unsigned long px_bar, px_line, px_hlbg, px_menu, px_blue, px_green, px_grey, px_gold,
    px_white, px_dark, px_tip, px_red, px_goldd, px_orange;
static int blink;                            /* the drives icon: the phase of blinking (activity) */
enum { ACT_IDLE, ACT_IO, ACT_SYNC, ACT_REPLUG };
static Atom a_state, a_fs, a_del, a_proto;
static double msg_t; static char msg[400];  /* the status bar message, shown for 10 s */
static int msg_warn; static char msg_next[400];  /* a warning (red): not replaced by a plain message for
                                                    its 10 s — that one is shown after it */
static int fs_res = 1;                      /* full screen: the resolution of the screen */
static int prev_w, prev_h;                  /* before full screen */

/* ---------- drives of this host (srusb -c) ---------- */
struct ud { char sys[64], kind[8], vp[16], serial[128], name[160], model[160], path[600]; int passed, act, drain; unsigned long long size; };   /* kind dir: a folder (srusb vdisk.c), path */
static struct ud uds[32]; static int nud, usb_in = -1, usb_out = -1, usb_auto = 1;
static int usb_sink;                     /* a drive pulled out while the session writes: srusb answers for it
                                            (srclient.conf unplug=answer; default — gone at once, as a DTU) */
static char usb_buf[4096]; static int usb_n;
static pid_t usb_pid; static const char *argv0; static int usb_tried;
static double usb_restart_t, usb_restart_w; static int usb_restarts;
static char usb_repass[32][600]; static int nrepass;     /* "/path" — a folder, otherwise sysfs name */
static int leave_kind;                   /* leaving with drives in the session: 1 another server, 2 exit */
static int usb_clean;                    /* srusb said "exit": gives everything back, folders' changes applied */
static void usb_snap(void);

/* ---------- RS-232: the serial port of the terminal (srusb srser.c) ---------- */
struct sp { char spec[300], name[160]; };  /* spec: a path, pty[:LINK], tcp:HOST:PORT; name: what the port is */
static struct sp sps[32], shs[16]; static int nsp, nsh;   /* found on this host; added by hand (serial.tsv) */
static char ser_cur[300];                /* the chosen one, "" — off (srclient.conf serial=SPEC|off) */
static int ser_conf;                     /* chosen in the window (else SR_SERIAL of srusb, if any) */
static char ser_ptyp[300], ser_ptyl[300];  /* srusb's pseudo-terminal now: the slave, the link */
static int ser_tcp_up;                   /* srusb's TCP line is connected */

/* ---------- servers (SRSS announcements) ---------- */
struct sv { char addr[32], host[64], ifs[3][80]; int nif, sessions, idles, cpus, clock; double load, seen;
            long up; };
static struct sv svs[16]; static int nsv, msock = -1;

/* ---------- cards ---------- */
struct cd { char tok[160], name[100]; };
static struct cd cds[64]; static int ncd;
static char cards_file[512];
/* card readers of this host: rds[], nrd, card_rdr, rdr_auto — srpcsc.c */
/* emulated card types: the server reads just the number (its scripts use no crypto processor);
   each needs its ATR and answers — srclient.c EMU */
static const char *CTYPES[] = { "MicroPayflex", "acos3_16k" };
#define NCTYPES (int)(sizeof CTYPES / sizeof CTYPES[0])

/* ---------- menus ---------- */
enum { M_MAIN, M_DTU, M_KBD, M_USB, M_CARDS, M_VIEW, M_HELP, M_RES, M_DEL, M_SRV, M_DRIVES, M_NEWTYPE, M_FDEL, M_LANG,
       M_RS232, M_SDEL };
enum { A_NONE, A_EXIT, A_RECONNECT, A_PASTE, A_LSYNC, A_LFLIP, A_USB, A_USB_AUTO, A_USB_SINK, A_DIR, A_FOLDER, A_FDEL, A_CARD, A_CARD_OUT,
       A_CARD_NEW, A_CARD_DEL, A_FULL, A_RES, A_RES_SCREEN, A_RES_WIN, A_RES_SESS, A_FS_RES, A_SRV, A_SRV_OTHER,
       A_RDR, A_RDR_COPY, A_RDR_AUTO, A_RDR_MODE, A_GET, A_ABOUT, A_CODES, A_LANG,
       A_SER_OFF, A_SER, A_SER_HAND, A_SER_ADD, A_SER_DEL, A_CARD_TGL, A_MENU, A_KEYS, A_MAC_NET, A_MAC_TYPE, A_MAC_CLIP, A_MIC };
#define F_SEP 1
#define F_DIS 2
#define F_CHK 4                             /* check box */
#define F_ON  8                             /* checked / selected */
#define F_RAD 16                            /* radio */
#define F_SUB 32                            /* arg: the submenu */
#define F_HDR 64                            /* a section title */
struct mi { char text[220], key[60]; int act, arg, fl; };
struct pop { Window w; XftDraw *d; int menu, arg, n, sel, x, y, wd, ht; struct mi it[48]; };
static struct pop pops[4]; static int npop, mb_cur = -1;
static const int mbar[] = { M_DTU, M_KBD, M_USB, M_CARDS, M_RS232, M_VIEW, M_HELP };
#define NMB 7
static int mbx[NMB + 1];                    /* x of the menu bar titles */
static const char *mb_title(int i);
static const char *hk_of(int act);          /* shortcuts: the window of shortcuts, srclient.conf key.* */
static void keys_open(void);
static int dtu_shown;                       /* the DTU code in the status bar (held 3 s), 0 — none */
static void doc_open(int code);
static const int RES[][2] = { {800, 600}, {1024, 768}, {1280, 720}, {1280, 800}, {1280, 1024},
    {1366, 768}, {1440, 900}, {1600, 900}, {1600, 1200}, {1680, 1050}, {1920, 1080}, {1920, 1200} };
#define NRES (int)(sizeof RES / sizeof RES[0])

/* status bar hit areas (click: menu, hover: tooltip) */
enum { H_SRV, H_RES, H_USB, H_CARD, H_CODE, H_SER, H_MIC };
struct hit { int x0, x1, kind; };
static struct hit hits[8]; static int nhit, hover = -1;
static double hover_t;
static Window tip; static XftDraw *tipd; static int tip_kind = -1;
static void tip_draw(void);

/* ---------- dialog ---------- */
enum { D_NEWCARD, D_DELCARD, D_INFO, D_SERVER, D_COPYCARD, D_DIR, D_SERIAL };
static struct { Window w; XftDraw *d; XIC ic; int open, kind, arg, wd, ht, bx[2], tail, s0, fy; char text[200], line[3][300]; } dlg;
/* dlg.tail: the bytes after the cursor (0: at the end — a text set before is edited from its end);
   s0, fy: the first byte shown in the field, its top (a click places the cursor) */
static XIM xim;

static void ui_msg(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void ui_warn(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void ui_status_redraw(void);
static void menus_refresh(void);
static void ui_title(void);

static unsigned long pix(unsigned rgb)
{
    XColor c; c.red = (rgb >> 16 & 255) * 257; c.green = (rgb >> 8 & 255) * 257; c.blue = (rgb & 255) * 257;
    c.flags = DoRed | DoGreen | DoBlue;
    XAllocColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)), &c);
    return c.pixel;
}
static void ui_paste(int why, int n)
{
    if (why == PC_QUEUED) ui_msg(_("Pasting %d characters (Esc: stop)"), n);
    else ui_msg(_("Paste stopped (%s): %d characters not typed"),
                why == PC_KEY ? _("a key") : why == PC_CARD ? _("card") :
                why == PC_SESSION ? _("another session") : _("connection lost"), n);
}
static void xcol(XftColor *c, unsigned rgb)
{
    XRenderColor r; r.red = (rgb >> 16 & 255) * 257; r.green = (rgb >> 8 & 255) * 257;
    r.blue = (rgb & 255) * 257; r.alpha = 0xffff;
    XftColorAllocValue(dpy, vis, DefaultColormap(dpy, DefaultScreen(dpy)), &r, c);
}
static int textw_f(XftFont *f, const char *s)
{
    XGlyphInfo g; XftTextExtentsUtf8(dpy, f, (const FcChar8 *)s, strlen(s), &g); return g.xOff;
}
static int textw(const char *s) { return textw_f(uf, s); }
static void text(XftDraw *d, XftColor *c, int x, int y, const char *s)   /* y: top of the line */
{
    XftDrawStringUtf8(d, c, uf, x, y + fa, (const FcChar8 *)s, strlen(s));
}
static void text_s(XftDraw *d, XftColor *c, int x, int y, const char *s)
{
    XftDrawStringUtf8(d, c, ufs, x, y + fsa, (const FcChar8 *)s, strlen(s));
}
static void fmt_size(unsigned long long b, char *o, int sz)
{
    if (!b) { snprintf(o, sz, "%s", _("no medium")); return; }
    if (b >= 1000000000ULL) snprintf(o, sz, "%.1f %s", b / 1e9, _("GB"));
    else snprintf(o, sz, "%.0f %s", b / 1e6, _("MB"));
    if (ru) { char *p = strchr(o, '.'); if (p) *p = ','; }
}
static const char *mac(void)                /* SN as 08:00:20:fe:00:a0 */
{
    static char b[40]; int i, n = 0;
    for (i = 0; SN[i] && n < 36; i++) { if (i && !(i & 1)) b[n++] = ':'; b[n++] = SN[i]; }
    b[n] = 0; return b;
}
static const char *card_label(int i)
{
    static char b[300];
    if (cds[i].name[0]) snprintf(b, sizeof b, "%s (%s)", cds[i].name, cds[i].tok);
    else snprintf(b, sizeof b, "%s", cds[i].tok);
    return b;
}
static int card_cur(void)                   /* the inserted virtual card in the list, -1 */
{
    char t[300]; int i;
    if (!card_in || card_rdr >= 0) return -1;
    snprintf(t, sizeof t, "%s.%s", CARD, CARDID);
    for (i = 0; i < ncd; i++) if (!strcmp(cds[i].tok, t)) return i;
    return -1;
}
static struct sv *sv_cur(void)
{
    int i, k; struct sv *b = 0;
    /* the announcement from the address connected to first: servers of other (isolated) terminal
       networks announce the same 192.168.0.1 among their interfaces (two test servers on one host) — of
       those, the freshest (a server gone or renumbered stops announcing: sv_expire) */
    for (i = 0; i < nsv; i++) if (!strcmp(svs[i].addr, srvname)) return &svs[i];
    for (i = 0; i < nsv; i++) {
        for (k = 0; k < svs[i].nif; k++) if (strstr(svs[i].ifs[k], srvname) && strchr(svs[i].ifs[k], ' ') &&
                                                !strncmp(strchr(svs[i].ifs[k], ' ') + 1, srvname, strlen(srvname)) &&
                                                (!b || svs[i].seen > b->seen)) { b = &svs[i]; break; }
    }
    return b;
}
/* servers silent for 2 min (an announcement every 20 s) — off the list */
#define SV_STALE 120
static int sv_expire(double t)
{
    int i, j = 0, n = nsv;
    for (i = 0; i < nsv; i++) if (mock || t - svs[i].seen <= SV_STALE) { if (i != j) svs[j] = svs[i]; j++; }
    nsv = j;
    return nsv != n;
}

/* the folder of the file F with its parents (~/.config may be missing in a new home) */
static void mkdir_for(const char *f)
{
    char d[512], *p; snprintf(d, sizeof d, "%s", f);
    for (p = d + 1; (p = strchr(p, '/')); *p++ = '/') { *p = 0; mkdir(d, 0755); }
}

/* ---------- cards file ---------- */
static void cards_save(void)
{
    FILE *f; int i;
    if (mock) return;
    mkdir_for(cards_file);
    if (!(f = fopen(cards_file, "w"))) { ui_warn("%s: %s", cards_file, strerror(errno)); return; }
    fprintf(f, "# srclient cards: TYPE.ID <tab> NAME (TYPE.ID: the token to register on the server)\n");
    for (i = 0; i < ncd; i++) fprintf(f, "%s\t%s\n", cds[i].tok, cds[i].name);
    fclose(f);
}
static void cards_load(void)
{
    FILE *f; char l[400], t[300]; int first = 0, cont = 0;
    const char *h = getenv("HOME");
    if (mock) return;
    snprintf(cards_file, sizeof cards_file, "%s/.config/srclient/cards.tsv", h ? h : ".");
    ncd = 0;
    if (!(f = fopen(cards_file, "r"))) first = errno == ENOENT;   /* unreadable: not written over */
    else {
        while (fgets(l, sizeof l, f) && ncd < 64) {
            char *tab, *e = l + strcspn(l, "\r\n"); int c = cont;
            cont = !strchr(l, '\n') && strlen(l) == sizeof l - 1; *e = 0;
            if (c || cont || !l[0] || l[0] == '#' || !strchr(l, '.')) continue;
            tab = strchr(l, '\t');
            if (tab) *tab++ = 0;
            snprintf(cds[ncd].tok, sizeof cds[ncd].tok, "%s", l);
            snprintf(cds[ncd].name, sizeof cds[ncd].name, "%s", tab ? tab : "");
            ncd++;
        }
        fclose(f);
    }
    if (first && *CARD && card_rdr < 0) {   /* no list yet: it starts with the card of -c/-C (later the
                                               list is the user's: a deleted card does not come back) */
        int i;
        snprintf(t, sizeof t, "%s.%s", CARD, CARDID);
        for (i = 0; i < ncd && strcmp(cds[i].tok, t); i++) ;
        if (i == ncd && ncd < 64) { snprintf(cds[ncd].tok, sizeof cds[ncd].tok, "%s", t); cds[ncd++].name[0] = 0; cards_save(); }
    }
}
/* ---------- folders: ~/.config/srclient/folders.tsv, a path per line — a folder passed once stays in
   the list (srusb vdisk.c makes it a flash drive); a folder gone (deleted, moved) is shown grey.
   "+/path": in the session when the emulator exited (or died) — passed again at the next start ---------- */
struct fo { char path[600], serial[24]; int on; };
static struct fo fos[32]; static int nfo;
/* the serial number srusb gives the folder (vdisk.c vd_new): FNV-1a 64 of HOSTNAME:/real/path */
static void folder_serial(const char *p, char *o, int sz)
{
    unsigned long long h = 14695981039346656037ULL; const unsigned char *q; char hn[256];
    gethostname(hn, sizeof hn); hn[sizeof hn - 1] = 0;
    for (q = (const unsigned char *)hn; *q; q++) { h ^= *q; h *= 1099511628211ULL; }
    h ^= ':'; h *= 1099511628211ULL;
    for (q = (const unsigned char *)p; *q; q++) { h ^= *q; h *= 1099511628211ULL; }
    snprintf(o, sz, "SRDIR%015llX", h & 0xfffffffffffffffULL);
}
static void folders_file(char *p, int sz)
{
    const char *h = getenv("HOME");
    snprintf(p, sz, "%s/.config/srclient/folders.tsv", h ? h : ".");
}
static void folders_save(void)
{
    char p[512]; FILE *f; int i;
    if (mock) return;
    folders_file(p, sizeof p); mkdir_for(p);
    if (!(f = fopen(p, "w"))) { ui_warn("%s: %s", p, strerror(errno)); return; }
    fprintf(f, "# srclient folders passed as flash drives (srusb): a path per line\n");
    for (i = 0; i < nfo; i++) fprintf(f, "%s%s\n", fos[i].on ? "+" : "", fos[i].path);
    fclose(f);
}
static void folders_load(void)
{
    char p[512], l[700]; FILE *f; int cont = 0;
    if (mock) return;
    folders_file(p, sizeof p); nfo = 0;
    if (!(f = fopen(p, "r"))) return;
    while (fgets(l, sizeof l, f) && nfo < 32) {
        int c = cont;                        /* a line longer than l: dropped */
        cont = !strchr(l, '\n') && strlen(l) == sizeof l - 1; l[strcspn(l, "\r\n")] = 0;
        {   int on = l[0] == '+'; char *q = l + on;
            if (c || cont || q[0] != '/' || strlen(q) >= sizeof fos[0].path) continue;
            snprintf(fos[nfo].path, sizeof fos[nfo].path, "%s", q); folder_serial(q, fos[nfo].serial, sizeof fos[nfo].serial);
            fos[nfo].on = on; nfo++;
        }
    }
    fclose(f);
}
static int folder_find(const char *p) { int i; for (i = 0; i < nfo; i++) if (!strcmp(fos[i].path, p)) return i; return -1; }
static void folder_add(const char *p)
{
    char rp[PATH_MAX];
    if (!realpath(p, rp)) snprintf(rp, sizeof rp, "%s", p);
    if (folder_find(rp) >= 0 || nfo >= 32) return;
    snprintf(fos[nfo].path, sizeof fos[nfo].path, "%s", rp); folder_serial(rp, fos[nfo].serial, sizeof fos[nfo].serial);
    fos[nfo].on = 0; nfo++; folders_save();
}
static void folder_on(const char *p, int on)    /* in the session or not: kept for the next start */
{
    int i = folder_find(p);
    if (i >= 0 && fos[i].on != on) { fos[i].on = on; folders_save(); }
}
static int folder_ok(int i) { struct stat st; return stat(fos[i].path, &st) == 0 && S_ISDIR(st.st_mode); }
static void usb_cmd(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void folders_repass(void)        /* srusb started: the folders in the session before — again */
{
    int i, ch = 0;
    for (i = 0; i < nfo; i++) {
        if (!fos[i].on) continue;
        if (folder_ok(i)) usb_cmd("dir %s", fos[i].path);
        else { fos[i].on = 0; ch = 1; }      /* gone meanwhile */
    }
    if (ch) folders_save();
}
static struct ud *folder_ud(int i)
{
    int k;
    for (k = 0; k < nud; k++) if (!strcmp(uds[k].kind, "dir") && !strcmp(uds[k].path, fos[i].path)) return &uds[k];
    return 0;
}
/* the path to show: ~ for the home directory, a long one with "…" in the middle (the menu and the
   tooltip within the window) */
static const char *folder_short(const char *path)
{
    static char b[620]; const char *h = getenv("HOME"); int hl = h ? strlen(h) : 0, n = 0, k, head, tail;
    unsigned char *q;
    if (hl && !strncmp(path, h, hl) && (path[hl] == '/' || !path[hl])) snprintf(b, sizeof b, "~%s", path + hl);
    else snprintf(b, sizeof b, "%s", path);
    for (q = (unsigned char *)b; *q; q++) n += (*q & 0xc0) != 0x80;          /* characters */
    if (n > 64) {                            /* the first 24 and the last 36 characters */
        for (q = (unsigned char *)b, k = 0; *q && !(k == 24 && (*q & 0xc0) != 0x80); q++) k += (*q & 0xc0) != 0x80;
        head = q - (unsigned char *)b;
        for (k = 0; *q && !(k == n - 24 - 36 && (*q & 0xc0) != 0x80); q++) k += (*q & 0xc0) != 0x80;
        tail = strlen((char *)q);
        memmove(b + head + 3, q, tail + 1); memcpy(b + head, "\xe2\x80\xa6", 3);
    }
    return b;
}
static const char *folder_show(int i) { return folder_short(fos[i].path); }

/* settings: ~/.config/srclient/srclient.conf, KEY=VALUE (resolution=WxH — chosen in the menu) */
static void conf_path(char *p, int sz)
{
    const char *h = getenv("HOME");
    snprintf(p, sz, "%s/.config/srclient/srclient.conf", h ? h : ".");
}
static int conf_get(const char *k, char *v, int sz)
{
    char p[512], l[1024]; FILE *f; int kl = strlen(k), r = 0, cont = 0;
    conf_path(p, sizeof p);
    if (!(f = fopen(p, "r"))) return 0;
    while (fgets(l, sizeof l, f)) {          /* a line longer than l: its rest is not a line */
        int whole = strchr(l, '\n') || strlen(l) < sizeof l - 1, c = cont;
        cont = !whole;
        if (c || !whole || strncmp(l, k, kl) || l[kl] != '=') continue;
        l[strcspn(l, "\r\n")] = 0; snprintf(v, sz, "%s", l + kl + 1); r = 1;
    }
    fclose(f);
    return r;
}
static void conf_set(const char *k, const char *v)
{
    char p[512], t[520], l[1024]; FILE *f, *o; int kl = strlen(k), cont = 0;
    if (mock) return;
    conf_path(p, sizeof p); snprintf(t, sizeof t, "%s.new", p);
    mkdir_for(p);
    if (!(o = fopen(t, "w"))) return;
    if ((f = fopen(p, "r"))) {
        while (fgets(l, sizeof l, f)) {      /* too long lines: dropped */
            int whole = strchr(l, '\n') || strlen(l) < sizeof l - 1, c = cont;
            cont = !whole;
            if (!c && whole && (strncmp(l, k, kl) || l[kl] != '=')) fputs(l, o);
        }
        fclose(f);
    } else fprintf(o, "# srclient settings (the window menu writes them)\n");
    if (v) fprintf(o, "%s=%s\n", k, v);     /* no value: the line is removed */
    fclose(o); rename(t, p);
}
/* the resolution at start (no -g): the saved one, else 1680x1050 if the window fits the work area
   of the desktop (with the title bar, the menu and status bars), else the largest that fits */
static void ui_start_res(int *w, int *h)
{
    char v[64]; int i, aw = DisplayWidth(dpy, DefaultScreen(dpy)), ah = DisplayHeight(dpy, DefaultScreen(dpy)), bars;
    Atom t; int fmt; unsigned long n, rest; unsigned char *d = 0;
    if (conf_get("resolution", v, sizeof v) && sscanf(v, "%dx%d", w, h) == 2 && *w >= 640 && *h >= 480) return;
    if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "_NET_WORKAREA", False), 0, 4, False,
                           XA_CARDINAL, &t, &fmt, &n, &rest, &d) == Success && d && n >= 4) {
        aw = ((long *)d)[2]; ah = ((long *)d)[3];
    }
    if (d) XFree(d);
    bars = 2 * (12 + 10) + 36;               /* menu and status bars (Sans-10), the title bar and borders */
    if (1680 + 8 <= aw && 1050 + bars <= ah) { *w = 1680; *h = 1050; return; }
    for (i = NRES - 1; i >= 0; i--)
        if (RES[i][0] + 8 <= aw && RES[i][1] + bars <= ah) { *w = RES[i][0]; *h = RES[i][1]; return; }
    *w = 1024; *h = 768;
}
static void res_choose(int w, int h)      /* a resolution chosen by the user: kept for the next start */
{
    char v[32];
    set_resolution(w, h);
    snprintf(v, sizeof v, "%dx%d", W, H); conf_set("resolution", v);
}
static void card_set(const char *tok)
{
    char t[200], *dot;
    snprintf(t, sizeof t, "%s", tok);
    if (!(dot = strchr(t, '.'))) return;
    *dot = 0; snprintf(CARD, sizeof CARD, "%s", t); snprintf(CARDID, sizeof CARDID, "%s", dot + 1);
}
/* insert the card TOK: at once, or (another card in) after the current one is out */
static void card_put(const char *tok)
{
    if (card_in && !mock) {
        card(0);
        snprintf(card_swap_tok, sizeof card_swap_tok, "%s", tok); card_swap_t = now() + 2;
        return;
    }
    if (card_in) card(0);
    card_set(tok); card(1);
}
static void card_out(void)
{
    if (!card_in) return;
    card(0); card_rdr = -1; ui_msg("%s", _("Card removed"));
}
static void card_insert(int i)              /* the inserted one chosen again: removed */
{
    if (i < 0 || i >= ncd) return;
    if (i == card_cur()) { card_out(); return; }
    card_rdr = -1; card_put(cds[i].tok);
    ui_msg(_("Card inserted: %s"), card_label(i));
}
static void card_from_reader(int r)
{
    char tok[200];
    if (r < 0 || r >= nrd || !rds[r].present) return;
    card_rdr = r;
    snprintf(tok, sizeof tok, "%s.%s", rds[r].type[0] ? rds[r].type : "Asyncunknown", rds[r].id[0] ? rds[r].id : "0");
    card_put(tok);
    if (card_in || card_swap_t > 0 || mock)
        ui_msg(_("The card of %s: in the session"), rds[r].name);
    else ui_warn(_("The card of %s: no connection to it (another program has it?)"), rds[r].name);
}
/* srpcsc.c: a card put into reader R — into the session (as into the slot of a DTU), or a note */
static void rdr_inserted(int r)
{
    if (rdr_auto) card_from_reader(r);
    else ui_msg(_("A card in %s: Cards — to put it into the session"), rds[r].name);
}
/* ... taken out of reader R: out of the session too, if it was there */
static void rdr_removed(int r)
{
    if (card_rdr != r) return;
    if (card_swap_t > 0) { card_swap_t = 0; card_rdr = -1; }      /* it was to go in after the other */
    if (card_in) {
        card(0);
        ui_msg(_("The card is out of %s: out of the session too"), rds[r].name);
    }
}
static void card_add(const char *tok, const char *name)
{
    if (ncd >= 64) return;
    snprintf(cds[ncd].tok, sizeof cds[ncd].tok, "%s", tok);
    snprintf(cds[ncd].name, sizeof cds[ncd].name, "%s", name);
    ncd++; cards_save();
    /* the token to the clipboard: for registering it on the server */
    free(clip_text); clip_text = (unsigned char *)strdup(tok); clip_len = strlen(tok);
    XSetSelectionOwner(dpy, XInternAtom(dpy, "CLIPBOARD", False), win, CurrentTime);
    XSetSelectionOwner(dpy, XA_PRIMARY, win, CurrentTime);
    fprintf(stderr, "card created: %s %s\n", tok, name);
}
static void card_new(int type, const char *name)
{
    unsigned char r[8]; int fd, i; char tok[100], *p;
    if ((fd = open("/dev/urandom", O_RDONLY)) < 0 || read(fd, r, 8) != 8) { if (fd >= 0) close(fd); return; }
    close(fd);
    p = tok + sprintf(tok, "%s.", CTYPES[type < NCTYPES ? type : 0]);
    for (i = 0; i < 8; i++) p += sprintf(p, "%02x", r[i]);
    card_add(tok, name);
}
static void card_delete(int i)
{
    if (i < 0 || i >= ncd) return;
    if (i == card_cur()) card(0);
    ui_msg(_("Virtual card destroyed: %s"), card_label(i));
    memmove(cds + i, cds + i + 1, (ncd - i - 1) * sizeof *cds); ncd--;
    cards_save();
}

/* ---------- srusb ---------- */
static void usb_cmd(const char *f, ...)
{
    char l[1000]; va_list ap; int n;
    va_start(ap, f); n = vsnprintf(l, sizeof l - 1, f, ap); va_end(ap);
    if (n >= (int)sizeof l - 1) return;      /* too long: not cut (dir_pass keeps paths shorter) */
    if (mock) {                              /* the made-up drives: pass / give back at once */
        char c[16], sys[64]; int i;
        if (sscanf(l, "%15s %63s", c, sys) == 2)
            for (i = 0; i < nud; i++) if (!strcmp(uds[i].sys, sys)) {
                uds[i].passed = !strcmp(c, "pass");
                ui_msg(uds[i].passed ? _("%s: passed to the session")
                                     : _("%s: given back to this computer"), uds[i].name);
            }
        menus_refresh(); ui_status_redraw(); return;
    }
    if (usb_out < 0) return;
    l[n++] = '\n';
    if (write(usb_out, l, n) < 0) { close(usb_out); usb_out = -1; }
}
static void usb_stop(void)
{
    if (usb_out >= 0) close(usb_out);         /* srusb gives the drives back and exits */
    if (usb_in >= 0) close(usb_in);
    usb_in = usb_out = -1; nud = 0;
    if (usb_pid > 0) waitpid(usb_pid, 0, 0);
    usb_pid = 0;
}
static void usb_start(const char *a0)
{
    char path[600]; int pi[2], po[2]; const char *e = getenv("SR_USB_BIN");
    if (getenv("SR_USB") && !strcmp(getenv("SR_USB"), "0")) return;
    if (e) snprintf(path, sizeof path, "%s", e);
    else {
        snprintf(path, sizeof path, "%s", a0);
        if (strrchr(path, '/')) strcpy(strrchr(path, '/') + 1, "srusb"); else strcpy(path, "srusb");
    }
    if (strchr(path, '/') && access(path, X_OK)) { fprintf(stderr, "no %s: USB passthrough off\n", path); return; }
    if (pipe(pi) || pipe(po)) return;
    if (!(usb_pid = fork())) {
        dup2(po[0], 0); dup2(pi[1], 1); close(pi[0]); close(po[1]);
        if (ConnectionNumber(dpy) > 2) close(ConnectionNumber(dpy));
        if (getenv("SR_USB_PORT"))                       /* another client on this host has 7777 */
            execlp(path, "srusb", "-c", "-n", SN, "-p", getenv("SR_USB_PORT"), srvname, (char *)0);
        execlp(path, "srusb", "-c", "-n", SN, srvname, (char *)0);
        perror(path); _exit(127);
    }
    close(po[0]); close(pi[1]);
    usb_in = pi[0]; usb_out = po[1];
    fcntl(usb_in, F_SETFL, O_NONBLOCK);
    fcntl(usb_in, F_SETFD, FD_CLOEXEC); fcntl(usb_out, F_SETFD, FD_CLOEXEC);
    usb_cmd("auto %d", usb_auto);
    usb_cmd("sink %d", usb_sink);
    if (ser_conf) usb_cmd("serial %s", ser_cur[0] ? ser_cur : "off");
}
static struct ud *ud_find(const char *sys)
{
    int i;
    for (i = 0; i < nud; i++) if (!strcmp(uds[i].sys, sys)) return &uds[i];
    return 0;
}
/* "note KEY\tARG...": srusb's messages in the window's language (the arguments — strings) */
static const struct { const char *key, *en; int warn; } NOTES[] = {
    { "nodev", N_("%s: %s (udev rule 70-srusb.rules?)"), 1 },
    { "claim", N_("%s: interface %s is not taken: %s"), 1 },
    { "hostmount", N_("%s: mounted on this computer (%s) — not passed"), 1 },
    { "notserved", N_("%s: not in the session any more (logout?) — given back, pass it again"), 1 },
    { "hostbusy", N_("%s: mounted on this computer (%s) and in use: %s — close them, then pass it"), 1 },
    { "nosuch", N_("%s: no such device") },
    { "notdir", N_("%s: not a folder") },
    { "locked", N_("%s: passed already — this folder, one inside it or the one it is inside of (maybe by another emulator)"), 1 },
    { "already", N_("%s: passed already") },
    { "replug", N_("%s: plugged in again") },
    { "gone", N_("%s: the folder is gone — given back"), 1 },
    { "lost", N_("%s: the folder is gone — the session's changes are NOT saved"), 1 },
    { "sernodev", N_("RS-232: %s: %s"), 1 },
    { "werr", N_("%s: the session's writes are refused — no room for them on this computer (%s)"), 1 },
};
static void usb_note(char *l)
{
    char *a[8] = { "", "", "", "", "", "", "", "" }, *k = l, *t; int n = 0, i;
    if ((t = strchr(l, '\t'))) { *t++ = 0; while (n < 8 && t) { a[n++] = t; if ((t = strchr(t, '\t'))) *t++ = 0; } }
    if (!strcmp(k, "sync")) {                /* PATH NEW CHANGED MOVED DELETED FLAGS (c — conflicts, e — errors) */
        ui_msg(_("%s: %s new, %s changed, %s moved, %s deleted%s%s"),
               folder_short(a[0]), a[1], a[2], a[3], a[4],
               strchr(a[5], 'c') ? _(" (changed on both sides: this computer's kept, the session's — *.from-session)") : "",
               strchr(a[5], 'e') ? _(" (errors: see the log)") : "");
        return;
    }
    for (i = 0; i < (int)(sizeof NOTES / sizeof NOTES[0]); i++)
        if (!strcmp(k, NOTES[i].key)) {
            const char *f = _(NOTES[i].en), *p0 = folder_short(a[0]);
            if (NOTES[i].warn) ui_warn(f, p0, a[1], a[2], a[3]); else ui_msg(f, p0, a[1], a[2], a[3]);
            return;
        }
    ui_msg("%s %s %s", k, a[0], a[1]);
}
static void usb_line(char *l)
{
    char sys[64], st[16], kind[8], vp[16], ser[128]; unsigned long long sz; int off = 0; struct ud *u;
    fprintf(stderr, "srusb> %s\n", l);
    if (!strcmp(l, "exit")) { usb_snap(); usb_clean = 1; return; }
    if (sscanf(l, "dev %63s %15s %7s %15s %127s %llu %n", sys, st, kind, vp, ser, &sz, &off) >= 6 && off) {
        int was;
        if (!(u = ud_find(sys))) {
            if (nud >= 32) return;
            u = &uds[nud++]; memset(u, 0, sizeof *u); snprintf(u->sys, sizeof u->sys, "%s", sys);
            was = -1;
        } else was = u->passed;
        snprintf(u->kind, sizeof u->kind, "%s", kind); snprintf(u->vp, sizeof u->vp, "%s", vp);
        snprintf(u->serial, sizeof u->serial, "%s", strcmp(ser, "-") ? ser : "");
        snprintf(u->name, sizeof u->name, "%s", l + off); u->size = sz;
        u->passed = !strcmp(st, "passed");
        if (!u->passed) u->drain = 0;
        if (!u->passed) {                    /* passed before srusb died: again */
            int k;
            for (k = 0; k < nrepass; k++)
                if (!strcmp(usb_repass[k], sys)) { usb_repass[k][0] = 0; usb_cmd("pass %s", sys); break; }
        }
        if (!strcmp(kind, "dir") && was == -1) ui_msg(_("Folder %s: in the session as a flash drive"), u->name);
        else if (u->passed && was != 1) ui_msg(_("%s: passed to the session"), u->name);
        else if (!u->passed && was == 1) ui_msg(_("%s: given back to this computer"), u->name);
        else if (was == -1) ui_msg(_("%s: on this computer (the drives icon: pass to the session)"), u->name);
    } else if (sscanf(l, "drain %63s", sys) == 1 && (u = ud_find(sys))) {
        /* given back: srusb waits until the session has written all (DRAIN_QUIET s quiet) */
        u->drain = 1;
        ui_warn(_("%s: waiting until the session has written everything — do not unplug"), u->name);
    } else if (sscanf(l, "undrain %63s", sys) == 1 && (u = ud_find(sys))) {
        u->drain = 0; ui_msg(_("%s: stays in the session"), u->name);
    } else if (sscanf(l, "lost %63s %llu", sys, &sz) == 2) {
        char b[32]; fmt_size(sz, b, sizeof b);
        ui_warn(_("The drive was pulled out while the session was writing: %s not written to it"), b);
    } else if (sscanf(l, "act %63s %15s", sys, st) == 2 && (u = ud_find(sys))) {
        u->act = !strcmp(st, "io") ? ACT_IO : !strcmp(st, "sync") ? ACT_SYNC : !strcmp(st, "replug") ? ACT_REPLUG : ACT_IDLE;
        if (tip && tip_kind == H_USB) tip_draw();
    } else if (sscanf(l, "path %63s %n", sys, &off) == 1 && off && (u = ud_find(sys))) {
        snprintf(u->path, sizeof u->path, "%s", l + off);
        folder_add(u->path);                 /* passed (also srusb -f): kept in the list */
        folder_on(u->path, 1);
    } else if (sscanf(l, "del %63s", sys) == 1 && (u = ud_find(sys))) {
        /* given back: by the user, the session (logout), another server — not passed at the next
           start; given back on Exit — passed again */
        if (!strcmp(u->kind, "dir") && leave_kind != 2) folder_on(u->path, 0);
        if (strstr(l + 4, " gone")) ;           /* the folder is gone: the note said it */
        else if (!strcmp(u->kind, "dir")) ui_msg(_("%s: given back (the changes are in the folder)"), u->name);
        else ui_msg(_("%s: unplugged"), u->name);
        *u = uds[--nud];
    } else if (sscanf(l, "busy %63s %n", sys, &off) == 1 && off) {
        u = ud_find(sys);
        ui_warn(_("%s: used by another program on this computer (%s) — not passed"), u ? u->name : sys, l + off);
    } else if (!strncmp(l, "ser ", 4)) {          /* the serial port: dev PATH | pty PATH LINK | off */
        char k[8], a1[300], a2[300]; int m = sscanf(l + 4, "%7s %299s %299s", k, a1, a2);
        ser_ptyp[0] = ser_ptyl[0] = 0; ser_tcp_up = 0;
        if (m == 3 && !strcmp(k, "pty")) {
            snprintf(ser_ptyp, sizeof ser_ptyp, "%s", a1); snprintf(ser_ptyl, sizeof ser_ptyl, "%s", a2);
            if (!ser_conf) snprintf(ser_cur, sizeof ser_cur, "pty:%.290s", a2);
            ui_msg(_("RS-232: pseudo-terminal %s (link %s)"), a1, folder_short(a2));
        } else if (m >= 2 && !strcmp(k, "dev")) {
            if (!ser_conf) snprintf(ser_cur, sizeof ser_cur, "%s", a1);
            ui_msg(_("RS-232: %s"), a1);
        } else if (m >= 2 && !strcmp(k, "tcp")) {
            ser_tcp_up = 1;
            if (!ser_conf) snprintf(ser_cur, sizeof ser_cur, "tcp:%.290s", a1);
            ui_msg(_("RS-232: TCP %s connected"), a1);
        } else if (!strcmp(k, "off")) ui_msg("%s", _("RS-232: off"));
    } else if (!strncmp(l, "note ", 5)) usb_note(l + 5);
    else if (!strncmp(l, "msg ", 4)) ui_msg("%s", l + 4);
    menus_refresh(); ui_status_redraw();
}
static void usb_snap(void)              /* what is passed now: to be passed again after a restart */
{
    int i;
    for (i = nrepass = 0; i < nud && nrepass < 32; i++)
        if (uds[i].passed) snprintf(usb_repass[nrepass++], 600, "%s", !strcmp(uds[i].kind, "dir") ? uds[i].path : uds[i].sys);
}
/* srusb died: started again in 2 s (at most 5 times a minute), the drives passed then are passed
   again (folders at once, flash drives when srusb lists them) — a folder's changes not yet applied
   are lost with srusb */
static void usb_read(void)
{
    int n = read(usb_in, usb_buf + usb_n, sizeof usb_buf - 1 - usb_n); char *nl;
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
        close(usb_in); usb_in = -1; close(usb_out); usb_out = -1;
        waitpid(usb_pid, 0, WNOHANG);
        if (!usb_clean) usb_snap();
        nud = 0;
        if (now() - usb_restart_w > 60) { usb_restart_w = now(); usb_restarts = 0; }
        if (usb_restarts++ < 5) {
            usb_restart_t = now() + 2;
            if (usb_clean) ui_msg("%s", _("srusb stopped: restarting"));
            else ui_warn("%s", _("srusb exited: restarting (folders' changes not yet applied are lost)"));
        } else ui_warn("%s", _("USB passthrough stopped (srusb exits again and again, see the log)"));
        usb_clean = 0;
        menus_refresh(); ui_status_redraw(); return;
    }
    if (n < 0) return;
    usb_n += n;
    while ((nl = memchr(usb_buf, '\n', usb_n))) {
        *nl = 0; usb_line(usb_buf);
        usb_n -= nl + 1 - usb_buf; memmove(usb_buf, nl + 1, usb_n);
    }
    if (usb_n == (int)sizeof usb_buf - 1) usb_n = 0;
}

/* ---------- servers: SRSS announcements on 224.101.101.101:7009 (every 20 s) ---------- */
static void sv_open(void)
{
    struct sockaddr_in a; struct ip_mreq m; int one = 1;
    if ((msock = socket(AF_INET, SOCK_DGRAM, 0)) < 0) return;
    setsockopt(msock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(7009);
    if (bind(msock, (struct sockaddr *)&a, sizeof a) < 0) { close(msock); msock = -1; return; }
    /* the group on every IPv4 interface: with INADDR_ANY only the one of the default route (the
       terminal network is another one) */
    m.imr_multiaddr.s_addr = inet_addr("224.101.101.101");
    {   struct ifconf ic; struct ifreq ifr[64]; int i;   /* SIOCGIFCONF: Solaris 10 has no getifaddrs */
        ic.ifc_len = sizeof ifr; ic.ifc_req = ifr;
        if (ioctl(msock, SIOCGIFCONF, &ic) == 0)
            for (i = 0; i < ic.ifc_len / (int)sizeof ifr[0]; i++) {
                struct ifreq f = ifr[i];
                if (ifr[i].ifr_addr.sa_family != AF_INET || ioctl(msock, SIOCGIFFLAGS, &f) < 0 ||
                    (f.ifr_flags & IFF_LOOPBACK) || !(f.ifr_flags & IFF_MULTICAST)) continue;
                m.imr_interface = ((struct sockaddr_in *)&ifr[i].ifr_addr)->sin_addr;
                setsockopt(msock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m);
            }
    }
}
static const char *hexip(const char *h)
{
    static char b[4][32]; static int k; struct in_addr a;
    a.s_addr = htonl(strtoul(h, 0, 16)); k = (k + 1) & 3;
    snprintf(b[k], sizeof b[k], "%s", inet_ntoa(a)); return b[k];
}
static int masklen(const char *h) { unsigned long m = strtoul(h, 0, 16); int n = 0; while (m & 0x80000000UL) { n++; m <<= 1; } return n; }
static void sv_read(void)
{
    char b[2048], v[64], *l; struct sockaddr_in a; socklen_t al = sizeof a; int n, i; struct sv *s;
    if ((n = recvfrom(msock, b, sizeof b - 1, 0, (struct sockaddr *)&a, &al)) <= 0) return;
    b[n] = 0;
    if (strncmp(b, "host=", 5)) return;
    for (i = 0; i < nsv && strcmp(svs[i].addr, inet_ntoa(a.sin_addr)); i++) ;
    if (i == nsv) { if (nsv >= 16) return; nsv++; memset(&svs[i], 0, sizeof svs[i]); }
    s = &svs[i]; snprintf(s->addr, sizeof s->addr, "%s", inet_ntoa(a.sin_addr)); s->seen = now(); s->nif = 0;
    for (l = strtok(b, "\n"); l; l = strtok(0, "\n")) {
        char *p;
        if (!strncmp(l, "host=", 5)) {
            sscanf(l, "host=%63s", s->host);
            if ((p = strstr(l, " cpus="))) s->cpus = atoi(p + 6);
            if ((p = strstr(l, " clock="))) s->clock = atoi(p + 7);
            if ((p = strstr(l, " load="))) s->load = atof(p + 6);
            if ((p = strstr(l, " starttime=")) && strstr(l, " time="))
                s->up = atol(strstr(l, " time=") + 6) - atol(p + 11);
        } else if (!strncmp(l, "interface=", 10) && s->nif < 3) {
            char nm[32] = "", ip[16] = "", mk[16] = "";
            sscanf(l, "interface=%31s", nm);
            if ((p = strstr(l, " ip="))) sscanf(p + 4, "%15s", ip);
            if ((p = strstr(l, " mask="))) sscanf(p + 6, "%15s", mk);
            snprintf(s->ifs[s->nif++], sizeof s->ifs[0], "%s %s/%d", nm, hexip(ip), masklen(mk));
        } else if (!strncmp(l, "sessions=", 9)) sscanf(l, "sessions=%d idles=%d", &s->sessions, &s->idles);
    }
    (void)v;
    if (s == sv_cur()) ui_title();           /* the server's name in the title */
    menus_refresh();
    if (tip_kind == H_SRV) tip_kind = -2;     /* the tooltip: redraw with the new values */
}
static void server_switch(const char *addr)
{
    struct hostent *he;
    if (!strcmp(addr, srvname)) return;
    if (!mock) {
        if (!(he = gethostbyname(addr))) { ui_msg(_("Unknown server: %s"), addr); return; }
        memcpy(&srv.sin_addr, he->h_addr, 4); srvarg[0] = 0;
    }
    snprintf(srvname, sizeof srvname, "%s", mock ? addr : inet_ntoa(srv.sin_addr));
    fprintf(stderr, "server -> %s\n", srvname);
    if (!mock) {
        memset(conns, 0, sizeof conns); cc = act = 0;
        connect_7009();
        usb_stop(); usb_start(argv0);         /* USB to the new server (and its SN: sn_pick) */
        sn_changed = 0;
    }
    ui_title(); ui_msg(_("Connected to %s"), srvname);
}
/* leaving (another server, Exit, the window closed) while drives are in the session: they are given
   back first, as with the tick taken off (srusb waits until the session has written all: SRSS aborts
   the drive's I/O once the terminal leaves the server), then it is done; asked again — at once */
static char leave_addr[256]; static double leave_t;
#define LEAVE_MAX 600.0                  /* s: then left anyway */
static int usb_busy(void)
{
    int i, n = 0;
    if (usb_in < 0) return 0;
    for (i = 0; i < nud; i++) n += uds[i].passed;
    return n;
}
static void leave_note(void)
{
    int n = usb_busy();
    if (leave_kind == 2) ui_warn(_("Exit: waiting until the session has written to the drives (%d) — Exit again: at once"), n);
    else ui_warn(_("To %s: waiting until the session has written to the drives (%d) — choose it again: at once"), leave_addr, n);
}
static void leave_do(int kind, const char *addr)
{
    leave_kind = 0; msg_warn = 0; msg_next[0] = 0;   /* the waiting note is over */
    if (kind == 2) exit(0);
    server_switch(addr);
}
static void leave(int kind, const char *addr)
{
    int i;
    if (kind == 1 && !strcmp(addr, srvname)) return;
    if (leave_kind || !usb_busy()) { leave_do(kind, addr); return; }
    leave_kind = kind; snprintf(leave_addr, sizeof leave_addr, "%s", addr ? addr : ""); leave_t = now();
    for (i = 0; i < nud; i++)
        if (uds[i].passed && !uds[i].drain) usb_cmd("release %s", uds[i].sys);
    fprintf(stderr, "leaving (%s): the drives are given back first\n", kind == 2 ? "exit" : addr);
    leave_note();
}
static void leave_tick(double t)
{
    if (!leave_kind) return;
    if (!usb_busy() || t - leave_t > LEAVE_MAX) {
        if (usb_busy()) fprintf(stderr, "leaving: the drives still busy after %.0f s: left anyway\n", LEAVE_MAX);
        leave_do(leave_kind, leave_addr);
    } else if (t - msg_t > 5) leave_note();
}

/* ---------- mock (-M): made-up things to look at the window ---------- */
static void ui_mock(void)
{
    struct sv *s; double t = now();
    s = &svs[nsv++]; strcpy(s->addr, "192.168.0.1"); strcpy(s->host, "ts-a"); s->cpus = 2; s->clock = 2000;
    s->load = 0.12; s->up = 3 * 3600 + 25 * 60; s->sessions = 3; s->idles = 1; s->seen = t - 6; s->nif = 2;
    strcpy(s->ifs[0], "net0 10.0.0.34/24"); strcpy(s->ifs[1], "net1 192.168.0.1/20");
    s = &svs[nsv++]; strcpy(s->addr, "192.168.0.2"); strcpy(s->host, "ts-b"); s->cpus = 4; s->clock = 2400;
    s->load = 0.71; s->up = 26 * 3600; s->sessions = 12; s->idles = 4; s->seen = t - 13; s->nif = 2;
    strcpy(s->ifs[0], "net0 10.0.0.36/24"); strcpy(s->ifs[1], "net1 192.168.0.2/20");
    strcpy(uds[0].sys, "7-1.2"); strcpy(uds[0].kind, "disk"); strcpy(uds[0].vp, "dcba:4321");
    strcpy(uds[0].serial, "2512281036534615421820"); strcpy(uds[0].name, "SMARTBUY"); strcpy(uds[0].model, "MID-SSS PID-KKK");
    uds[0].size = 15728640000ULL; uds[0].passed = 1;
    strcpy(uds[1].sys, "3-2"); strcpy(uds[1].kind, "disk"); strcpy(uds[1].vp, "13fe:6300");
    strcpy(uds[1].serial, "070B3E5A2C4F8812"); strcpy(uds[1].name, "SILICONPWR"); strcpy(uds[1].model, "SP UFD U3");
    uds[1].size = 31457280000ULL; uds[1].passed = uds[1].drain = 1;   /* given back, the session still writes */
    strcpy(uds[2].sys, "3-4"); strcpy(uds[2].kind, "cd"); strcpy(uds[2].vp, "0e8d:1806");
    strcpy(uds[2].serial, "K5LH8292449"); strcpy(uds[2].name, "DRIVE01"); strcpy(uds[2].model, "Hitachi-LG Portable Super Multi Drive");
    uds[2].size = 4700000000ULL;
    nud = 3;
    strcpy(cds[0].tok, "MicroPayflex.0000beef00000002"); strcpy(cds[0].name, "user2");
    strcpy(cds[1].tok, "MicroPayflex.c5b09c5ae2266135"); strcpy(cds[1].name, "Иванов И. И.");
    strcpy(cds[2].tok, "MicroPayflex.000031db0000010a"); cds[2].name[0] = 0;
    ncd = 3;
    strcpy(rds[0].name, "Gemalto PC Twin Reader"); rds[0].present = 1;
    strcpy(rds[0].atr, "3b6900002494010301000100a9"); strcpy(rds[0].type, "MicroPayflex"); strcpy(rds[0].id, "000031db0000010a");
    strcpy(rds[1].name, "HID Global OMNIKEY 3x21"); rds[1].present = 0;
    nrd = 2;
    card_set(cds[0].tok); card_in = 1;
    strcpy(sps[0].spec, "/dev/ttyUSB0"); strcpy(sps[0].name, "FTDI USB Serial Converter FTEKO1C8");
    strcpy(sps[1].spec, "/dev/ttyS0"); strcpy(sps[1].name, "serial8250");
    nsp = 2;
    strcpy(shs[0].spec, "/dev/pts/3"); strcpy(shs[1].spec, "pty");
    nsh = 2;
    strcpy(ser_cur, "pty"); strcpy(ser_ptyp, "/dev/pts/7"); strcpy(ser_ptyl, "/run/user/1000/srserial");
}

/* ---------- RS-232 ---------- */
/* the ports of this host: USB adapters, modems (ACM), the real ones of /dev/ttyS* (a UART behind it);
   the name — from /dev/serial/by-id, else the driver */
static void ser_scan(void)
{
    static const char *pat[] = { "/dev/ttyUSB*", "/dev/ttyACM*", "/dev/ttyS*", "/dev/ttyAMA*" };
    char ids[16][2][300]; int nid = 0, k; size_t i; glob_t g; DIR *d; struct dirent *e;
    if (mock) return;
    if ((d = opendir("/dev/serial/by-id"))) {
        while ((e = readdir(d)) && nid < 16) {
            char l[600];
            if (e->d_name[0] == '.') continue;
            snprintf(l, sizeof l, "/dev/serial/by-id/%s", e->d_name);
            if (!realpath(l, ids[nid][0])) continue;
            {   char *n = ids[nid][1], *q;             /* usb-FTDI_USB_Serial_Converter_X-if00-port0 */
                snprintf(n, 300, "%s", strncmp(e->d_name, "usb-", 4) ? e->d_name : e->d_name + 4);
                if ((q = strstr(n, "-if"))) *q = 0;
                for (q = n; *q; q++) if (*q == '_') *q = ' ';
            }
            nid++;
        }
        closedir(d);
    }
    nsp = 0;
    for (k = 0; k < 4; k++) {
        if (glob(pat[k], 0, 0, &g)) continue;
        for (i = 0; i < g.gl_pathc && nsp < 32; i++) {
            const char *p = g.gl_pathv[i], *b = strrchr(p, '/') + 1; char f[300], v[64] = "", *name = sps[nsp].name; int j;
            snprintf(f, sizeof f, "/sys/class/tty/%s/type", b);
            if (k == 2) {                            /* ttyS: only with a UART behind (type != 0) */
                FILE *t = fopen(f, "r");
                if (!t) continue;
                if (!fgets(v, sizeof v, t)) v[0] = 0;
                fclose(t);
                if (atoi(v) == 0) continue;
            }
            snprintf(sps[nsp].spec, sizeof sps[nsp].spec, "%s", p); name[0] = 0;
            for (j = 0; j < nid; j++) if (!strcmp(ids[j][0], p)) snprintf(name, 160, "%.159s", ids[j][1]);
            if (!name[0]) {
                char l[300]; ssize_t r;
                snprintf(f, sizeof f, "/sys/class/tty/%s/device/driver", b);
                if ((r = readlink(f, l, sizeof l - 1)) > 0) { l[r] = 0; snprintf(name, 160, "%.159s", strrchr(l, '/') ? strrchr(l, '/') + 1 : l); }
            }
            nsp++;
        }
        globfree(&g);
    }
}
static void ser_hand_file(char *p, int sz)
{
    const char *h = getenv("HOME");
    snprintf(p, sz, "%s/.config/srclient/serial.tsv", h ? h : ".");
}
static void ser_hand_save(void)
{
    char p[512]; FILE *f; int i;
    if (mock) return;
    ser_hand_file(p, sizeof p); mkdir_for(p);
    if (!(f = fopen(p, "w"))) { ui_warn("%s: %s", p, strerror(errno)); return; }
    fprintf(f, "# srclient serial ports added by hand (RS-232 menu): a path or pty[:LINK] per line\n");
    for (i = 0; i < nsh; i++) fprintf(f, "%s\n", shs[i].spec);
    fclose(f);
}
static void ser_hand_load(void)
{
    char p[512], l[400]; FILE *f;
    ser_hand_file(p, sizeof p); nsh = 0;
    if (!(f = fopen(p, "r"))) return;
    while (fgets(l, sizeof l, f) && nsh < 16) {
        l[strcspn(l, "\r\n")] = 0;
        if (l[0] != '/' && strncmp(l, "pty", 3) && strncmp(l, "tcp:", 4)) continue;
        snprintf(shs[nsh].spec, sizeof shs[nsh].spec, "%.299s", l); shs[nsh].name[0] = 0; nsh++;
    }
    fclose(f);
}
static int ser_is_pty(const char *spec) { return !strncmp(spec, "pty", 3) && (!spec[3] || spec[3] == ':'); }
static void ser_choose(const char *spec)
{
    snprintf(ser_cur, sizeof ser_cur, "%s", spec);
    ser_conf = 1; conf_set("serial", spec[0] ? spec : "off");
    if (mock) {
        if (ser_is_pty(spec)) { strcpy(ser_ptyp, "/dev/pts/7"); snprintf(ser_ptyl, sizeof ser_ptyl, "%s", spec[3] ? spec + 4 : "/run/user/1000/srserial"); }
        ui_msg(spec[0] ? _("RS-232: %s") : "%s", spec[0] ? spec : _("RS-232: off"));
    } else usb_cmd("serial %s", spec[0] ? spec : "off");
    menus_refresh();
}
/* added in the dialog: a path (~ — home) or pty[:LINK]; chosen at once */
static void ser_hand_add(const char *t)
{
    char p[300]; const char *h = getenv("HOME"); int i;
    if (t[0] == '~' && (t[1] == '/' || !t[1]) && h) snprintf(p, sizeof p, "%s%s", h, t + 1);
    else snprintf(p, sizeof p, "%s", t);
    if (p[0] != '/' && !ser_is_pty(p) && (strncmp(p, "tcp:", 4) || !strchr(p + 4, ':'))) {
        ui_warn(_("RS-232: %s — a path (/dev/pts/3), pty or tcp:HOST:PORT is needed"), p);
        return;
    }
    for (i = 0; i < nsh && strcmp(shs[i].spec, p); i++) ;
    if (i == nsh && nsh < 16) { snprintf(shs[nsh].spec, sizeof shs[nsh].spec, "%s", p); shs[nsh++].name[0] = 0; ser_hand_save(); }
    ser_choose(p);
}
static const char *ser_label(const char *spec)
{
    static char b[400];
    if (!strncmp(spec, "tcp:", 4)) {
        snprintf(b, sizeof b, _("TCP %s%s"), spec + 4, !strcmp(spec, ser_cur) && !ser_tcp_up ? _(" (not connected)") : "");
    } else if (ser_is_pty(spec)) {
        const char *lk = spec[3] ? spec + 4 : _("$XDG_RUNTIME_DIR/srserial");
        if (!strcmp(spec, ser_cur) && ser_ptyp[0]) snprintf(b, sizeof b, _("Pseudo-terminal %s (%s)"), ser_ptyp, folder_short(ser_ptyl));
        else snprintf(b, sizeof b, _("New pseudo-terminal (%s)"), folder_short(lk));
    } else {
        struct stat st;
        snprintf(b, sizeof b, "%s%s", folder_short(spec), stat(spec, &st) ? _(" (no device)") : "");
    }
    return b;
}
/* ---------- menu contents ---------- */
static int add(struct mi *it, int n, int act, int arg, int fl, const char *key, const char *f, ...)
    __attribute__((format(printf, 7, 8)));
static int add(struct mi *it, int n, int act, int arg, int fl, const char *key, const char *f, ...)
{
    va_list ap;
    if (n >= 48) return n;
    va_start(ap, f); vsnprintf(it[n].text, sizeof it[n].text, f, ap); va_end(ap);
    snprintf(it[n].key, sizeof it[n].key, "%s", key ? key : "");
    it[n].act = act; it[n].arg = arg; it[n].fl = fl;
    return n + 1;
}
#define SEP(n) add(it, n, A_NONE, 0, F_SEP, 0, " ")
#define HDR(n, s) add(it, n, A_NONE, 0, F_HDR, 0, "%s", s)
static int ser_items(struct mi *it, int n)
{
    int i, off = usb_in < 0 && !mock ? F_DIS : 0;
    ser_scan();
    if (off) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", _("The port needs srusb (it is off)"));
    n = add(it, n, A_SER_OFF, 0, F_RAD | (!ser_cur[0] ? F_ON : 0) | off, 0, "%s",
            _("Off (nothing attached)"));
    n = HDR(n, _("Ports of this computer"));
    if (!nsp) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", _("none found"));
    for (i = 0; i < nsp; i++)
        n = add(it, n, A_SER, i, F_RAD | (!strcmp(sps[i].spec, ser_cur) ? F_ON : 0) | off, sps[i].name, "%s", sps[i].spec);
    if (nsh) n = HDR(n, _("Added by hand"));
    for (i = 0; i < nsh; i++)
        n = add(it, n, A_SER_HAND, i, F_RAD | (!strcmp(shs[i].spec, ser_cur) ? F_ON : 0) | off, 0, "%s", ser_label(shs[i].spec));
    n = SEP(n);
    n = add(it, n, A_SER_ADD, 0, off, 0, "%s", _("Add a port…"));
    n = add(it, n, A_NONE, M_SDEL, F_SUB | (nsh ? 0 : F_DIS), 0, "%s", _("Remove from the list"));
    return n;
}

static int servers_items(struct mi *it, int n)
{
    int i, cur = 0; char k[60];
    for (i = 0; i < nsv; i++) {
        int on = sv_cur() == &svs[i];
        cur |= on;
        snprintf(k, sizeof k, _("%d sessions"), svs[i].sessions);
        n = add(it, n, A_SRV, i, F_RAD | (on ? F_ON : 0), k, "%s  %s", svs[i].host, svs[i].addr);
    }
    if (!cur) n = add(it, n, A_NONE, 0, F_RAD | F_ON, _("no announcements"), "%s", srvname);
    n = add(it, n, A_SRV_OTHER, 0, 0, hk_of(A_SRV_OTHER), "%s", _("Another server…"));
    return n;
}
static int drives_items(struct mi *it, int n)
{
    int i; char sz[40];
    n = HDR(n, _("USB drives of this computer"));
    if (usb_in < 0 && !mock) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", _("USB passthrough is off (srusb)"));
    else {
        int k = 0;
        for (i = 0; i < nud; i++) k += strcmp(uds[i].kind, "dir") != 0;
        if (!k) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", _("No USB drives on this computer"));
    }
    {   int g;                               /* by kind: flash drives, then CD/DVD under their own title; folders below */
        for (g = 0; g < 2; g++) {
            int any = 0;
            for (i = 0; i < nud; i++) {
                if (!strcmp(uds[i].kind, "dir") || (g == 1) != !strcmp(uds[i].kind, "cd")) continue;
                if (!any++ && g) { n = SEP(n); n = HDR(n, _("USB CD/DVD drives")); }
                fmt_size(uds[i].size, sz, sizeof sz);
                /* the tick shows what was asked: given back — off at once, "waiting" while the session writes */
                n = add(it, n, A_USB, i, F_CHK | (uds[i].passed && !uds[i].drain ? F_ON : 0), sz, "%s%s", uds[i].name,
                        uds[i].passed && uds[i].drain ? _(" — waiting until the session has written") : "");
            }
        }
    }
    if (nfo) n = SEP(n);
    if (nfo) n = HDR(n, _("Folders of this computer"));
    for (i = 0; i < nfo; i++) {
        struct ud *u = folder_ud(i); int ok = folder_ok(i), on = u && u->passed, dr = on && u->drain;
        n = add(it, n, A_FOLDER, i, F_CHK | (on && !dr ? F_ON : 0) | ((!ok && !on) || (usb_in < 0 && !mock) ? F_DIS : 0),
                fos[i].serial, "%s%s%s", folder_show(i), ok ? "" : _(" (no folder)"),
                dr ? _(" — waiting until the session has written") : "");
    }
    return n;
}
static int menu_build(int m, int arg, struct mi *it)
{
    int n = 0, i;
    switch (m) {
    case M_MAIN:
        for (i = 0; i < NMB; i++) n = add(it, n, A_NONE, mbar[i], F_SUB, 0, "%s", mb_title(i));
        break;
    case M_HELP:
        n = add(it, n, A_CODES, 0, 0, hk_of(A_CODES), "%s", _("DTU error codes"));
        n = SEP(n);
        n = add(it, n, A_ABOUT, 0, 0, 0, "%s", _("About…"));
        n = SEP(n);
        n = add(it, n, A_NONE, M_LANG, F_SUB, 0, "%s", _("Language / Язык"));
        break;
    case M_LANG:                             /* each language in itself: English and the catalogs found */
        n = add(it, n, A_LANG, -1, F_RAD | (!lang_set[0] ? F_ON : 0), lang_name(lang_env), "%s",
                _("As in the settings of the environment"));
        n = SEP(n);
        n = add(it, n, A_LANG, -2, F_RAD | (!strcmp(lang_set, "en") ? F_ON : 0), 0, "%s", "English");
        for (i = 0; i < nlng; i++)
            n = add(it, n, A_LANG, i, F_RAD | (!strcmp(lang_set, lngs[i].code) ? F_ON : 0), 0, "%s", lngs[i].name);
        break;
    case M_DTU:
        n = HDR(n, _("Servers"));
        n = servers_items(it, n);
        n = SEP(n);
        n = add(it, n, A_RECONNECT, 0, 0, hk_of(A_RECONNECT), "%s", _("Reconnect"));
        n = SEP(n);
        /* the terminal's name for the server: one for this host, or one per terminal network */
        n = add(it, n, A_MAC_NET, 0, F_CHK | (sn_pernet ? F_ON : 0) | (sn_auto && !mock ? 0 : F_DIS),
                sn_auto ? hk_of(A_MAC_NET) : _("set by -n"), "%s",
                _("A pseudo-MAC of its own for each network"));
        n = add(it, n, A_MAC_TYPE, 0, SN[0] ? 0 : F_DIS, hk_of(A_MAC_TYPE), _("Pass the pseudo-MAC to the session (%s)"), SN);
        n = add(it, n, A_MAC_CLIP, 0, SN[0] ? 0 : F_DIS, hk_of(A_MAC_CLIP), _("Pass the pseudo-MAC to the clipboard (%s)"), SN);
        n = SEP(n);
        n = add(it, n, A_MIC, 0, F_CHK | (mic_on ? F_ON : 0), hk_of(A_MIC), "%s",
                _("The microphone of this computer to the session"));
        n = SEP(n);
        n = add(it, n, A_EXIT, 0, 0, hk_of(A_EXIT), "%s", _("Exit"));
        break;
    case M_SRV:
        n = servers_items(it, n);
        break;
    case M_KBD:
        n = add(it, n, A_PASTE, 0, 0, hk_of(A_PASTE), "%s", _("Pass the clipboard to the session"));
        n = add(it, n, A_GET, 0, 0, hk_of(A_GET) ? hk_of(A_GET) : _("srcopy in the session"), "%s",
                _("Get the clipboard of the session…"));
        n = SEP(n);
        n = add(it, n, A_LSYNC, 0, F_CHK | (lsync ? F_ON : 0), hk_of(A_LSYNC), "%s", _("Synchronize the keyboard layout"));
        n = add(it, n, A_LFLIP, 0, lsync ? 0 : F_DIS, hk_of(A_LFLIP), "%s", _("Fix a layout synchronization failure"));
        n = SEP(n);
        n = add(it, n, A_KEYS, 0, 0, hk_of(A_KEYS), "%s", _("Shortcuts…"));
        break;
    case M_USB:
        n = drives_items(it, n);
        n = SEP(n);
        n = add(it, n, A_DIR, 0, usb_in < 0 && !mock ? F_DIS : 0, hk_of(A_DIR), "%s", _("Pass a folder…"));
        n = add(it, n, A_NONE, M_FDEL, F_SUB | (nfo ? 0 : F_DIS), 0, "%s", _("Remove a folder from the list"));
        n = SEP(n);
        n = add(it, n, A_USB_AUTO, 0, F_CHK | (usb_auto ? F_ON : 0) | (usb_in < 0 && !mock ? F_DIS : 0), hk_of(A_USB_AUTO), "%s",
                _("Pass newly plugged drives to the session"));
        n = add(it, n, A_USB_SINK, 0, F_CHK | (usb_sink ? F_ON : 0) | (usb_in < 0 && !mock ? F_DIS : 0), hk_of(A_USB_SINK), "%s",
                _("Prevent a server failure on a sudden drive removal (by faking the drive)"));
        break;
    case M_DRIVES:
        n = drives_items(it, n);
        break;
    case M_FDEL:
        for (i = 0; i < nfo; i++) n = add(it, n, A_FDEL, i, 0, fos[i].serial, "%s", folder_show(i));
        break;
    case M_RS232:
        n = ser_items(it, n);
        break;
    case M_SDEL:
        for (i = 0; i < nsh; i++) n = add(it, n, A_SER_DEL, i, 0, 0, "%s", ser_label(shs[i].spec));
        break;
    case M_CARDS:
        n = HDR(n, _("Virtual cards"));
        if (!ncd) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", _("none (create one)"));
        for (i = 0; i < ncd; i++) n = add(it, n, A_CARD, i, F_RAD | (i == card_cur() ? F_ON : 0), 0, "%s", card_label(i));
        n = HDR(n, _("Card readers of this computer"));
        if (!nrd) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", _("none (PC/SC)"));
        for (i = 0; i < nrd; i++) {
            n = add(it, n, A_RDR, i, F_RAD | (card_in && card_rdr == i ? F_ON : 0) | (rds[i].present ? 0 : F_DIS),
                    rds[i].present ? rds[i].type : _("no card"), "%s", rds[i].name);
        }
        for (i = 0; i < nrd; i++) if (rds[i].present && rds[i].id[0])
            n = add(it, n, A_RDR_COPY, i, 0, 0, _("Copy the card of %s…"), rds[i].name);
        if (nrd) {
            n = add(it, n, A_RDR_AUTO, 0, F_CHK | (rdr_auto ? F_ON : 0), 0, "%s",
                    _("A card put into a reader: into the session"));
            /* adapted: the number read here, the server gets an old card of the type it knows (the card
               stays free for this computer); as is: the server reads the card itself */
            n = add(it, n, A_RDR_MODE, 0, F_RAD | (!rdr_asis ? F_ON : 0), 0, "%s",
                    _("Pass an adapted card (by its number)"));
            n = add(it, n, A_RDR_MODE, 1, F_RAD | (rdr_asis ? F_ON : 0), 0, "%s",
                    _("Pass the card as is"));
        }
        n = SEP(n);
        if (card_cur() >= 0)                 /* which one: the virtual card's name, the reader */
            n = add(it, n, A_CARD_OUT, 0, 0, hk_of(A_CARD_TGL), _("Remove the inserted card (%s)"),
                    cds[card_cur()].name[0] ? cds[card_cur()].name : cds[card_cur()].tok);
        else if (card_in && card_rdr >= 0 && card_rdr < nrd)
            n = add(it, n, A_CARD_OUT, 0, 0, hk_of(A_CARD_TGL), _("Remove the inserted card (reader %s)"),
                    rds[card_rdr].name);
        else if (card_in)
            n = add(it, n, A_CARD_OUT, 0, 0, hk_of(A_CARD_TGL), _("Remove the inserted card (%s.%s)"), CARD, CARDID);
        else n = add(it, n, A_CARD_OUT, 0, F_DIS, hk_of(A_CARD_TGL), "%s", _("No card inserted"));
        n = SEP(n);
        n = add(it, n, A_NONE, M_NEWTYPE, F_SUB, 0, "%s", _("Create a virtual card"));
        n = add(it, n, A_NONE, M_DEL, F_SUB | (ncd ? 0 : F_DIS), 0, "%s", _("Destroy a virtual card"));
        break;
    case M_NEWTYPE:
        for (i = 0; i < NCTYPES; i++) n = add(it, n, A_CARD_NEW, i, 0, 0, "%s…", CTYPES[i]);
        break;
    case M_DEL:
        for (i = 0; i < ncd; i++) n = add(it, n, A_CARD_DEL, i, 0, 0, "%s…", card_label(i));
        break;
    case M_VIEW:
        n = add(it, n, A_FULL, 0, F_CHK | (fullscr ? F_ON : 0), hk_of(A_FULL), "%s", _("Full screen"));
        n = add(it, n, A_FS_RES, 0, F_CHK | (fs_res ? F_ON : 0), hk_of(A_FS_RES), "%s", _("Full screen: the resolution of the current monitor"));
        n = SEP(n);
        n = add(it, n, A_NONE, M_RES, F_SUB, 0, _("Window size: %dx%d"), W, H);
        break;
    case M_RES: {                            /* full screen at the monitor's resolution: shown, grey */
        int lk = fullscr && fs_res && !kiosk ? F_DIS : 0;
        for (i = 0; i < NRES; i++)
            n = add(it, n, A_RES, i, F_RAD | (RES[i][0] == W && RES[i][1] == H ? F_ON : 0) | lk, 0, "%dx%d", RES[i][0], RES[i][1]);
        n = SEP(n);
        n = add(it, n, A_RES_SCREEN, 0, lk, 0, _("The screen: %dx%d"), DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy)));
        n = add(it, n, A_RES_WIN, 0, fullscr ? F_DIS : 0, hk_of(A_RES_WIN), "%s", _("Fit the current window"));
        if (sess_w) n = add(it, n, A_RES_SESS, 0, lk, hk_of(A_RES_SESS), _("As the session: %dx%d"), sess_w, sess_h);
        n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", _("A session keeps its size: the new one — after logout"));
        break; }
    }
    return n;
}

/* ---------- icons: icons/NAME.xpm — XPM is C, included; parsed here (no libXpm). A colour "s NAME"
   (symbolic) is the one given when drawn: the state of the thing (the server's LED, the port's shell,
   the drives' body, the card's border) ---------- */
#include "icons/server.xpm"
#include "icons/display.xpm"
#include "icons/mic.xpm"
#include "icons/rs232.xpm"
#include "icons/flash.xpm"
#include "icons/card-in.xpm"
#include "icons/card-out.xpm"
#include "icons/srclient-16.xpm"
#include "icons/srclient-22.xpm"
#include "icons/srclient-24.xpm"
#include "icons/srclient-32.xpm"
#define ICO_NC 192
struct ico { char **x; int w, h, nc, ok; unsigned rgb[ICO_NC]; unsigned long px[ICO_NC]; char none[ICO_NC], sym[ICO_NC];
             unsigned char *ix; };
static struct ico ico_server = { xpm_server }, ico_display = { xpm_display }, ico_mic = { xpm_mic }, ico_rs232 = { xpm_rs232 }, ico_flash = { xpm_flash },
                  ico_cardin = { xpm_card_in }, ico_cardout = { xpm_card_out };
static int ico_parse(struct ico *c, int alloc)   /* 0: not an XPM this reads (1 or 2 characters a pixel) */
{
    int cpp, i, x, y, k;
    if (c->ok) return c->ok > 0;
    c->ok = -1;
    if (sscanf(c->x[0], "%d %d %d %d", &c->w, &c->h, &c->nc, &cpp) != 4 || c->nc > ICO_NC || cpp < 1 || cpp > 2) return 0;
    for (i = 0; i < c->nc; i++) {           /* "KEY c #RRGGBB | c None [s NAME]" */
        char *l = c->x[1 + i] + cpp, t[16], v[32]; int n;
        c->rgb[i] = 0; c->none[i] = 0; c->sym[i] = 0;
        while (sscanf(l, " %15s %31s%n", t, v, &n) == 2) {
            if (!strcmp(t, "c")) { if (!strcasecmp(v, "None")) c->none[i] = 1; else if (v[0] == '#') c->rgb[i] = strtoul(v + 1, 0, 16); }
            else if (!strcmp(t, "s")) c->sym[i] = 1;
            l += n;
        }
        if (alloc && !c->none[i] && !c->sym[i]) c->px[i] = pix(c->rgb[i]);     /* once: a round trip each */
    }
    c->ix = malloc(c->w * c->h);
    for (y = 0; y < c->h; y++) for (x = 0; x < c->w; x++) {
        const char *q = c->x[1 + c->nc + y] + x * cpp;
        for (k = 0; k < c->nc && strncmp(c->x[1 + k], q, cpp); k++) ;
        c->ix[y * c->w + x] = k < c->nc ? k : 0;
    }
    c->ok = 1;
    return 1;
}
/* at X, Y; symbolic colours — SYM; a colour is drawn as its points (icons are small) */
static void icon(Drawable d, struct ico *c, int x, int y, unsigned long sym)
{
    XPoint pt[1024]; int i, n, k;
    if (!ico_parse(c, 1)) return;
    for (k = 0; k < c->nc; k++) {
        if (c->none[k]) continue;
        for (i = n = 0; i < c->w * c->h && n < 1024; i++)
            if (c->ix[i] == k) { pt[n].x = x + i % c->w; pt[n].y = y + i / c->w; n++; }
        if (!n) continue;
        XSetForeground(dpy, ugc, c->sym[k] ? sym : c->px[k]);
        XDrawPoints(dpy, d, ugc, pt, n, CoordModeOrigin);
    }
}
/* the window icon (_NET_WM_ICON: W, H, ARGB… for each size): icons/srclient-N.xpm (mkicon.py) */
static void wm_icon(void)
{
    static char **xs[] = { srclient_16, srclient_22, srclient_24, srclient_32 };
    unsigned long *d = 0; int n = 0, i, j;
    for (i = 0; i < 4; i++) {
        struct ico c; memset(&c, 0, sizeof c); c.x = xs[i];
        if (!ico_parse(&c, 0)) continue;
        d = realloc(d, (n + 2 + c.w * c.h) * sizeof *d);   /* format 32: longs */
        d[n++] = c.w; d[n++] = c.h;
        for (j = 0; j < c.w * c.h; j++) d[n++] = c.none[c.ix[j]] ? 0 : 0xff000000UL | c.rgb[c.ix[j]];
        free(c.ix);
    }
    if (n) XChangeProperty(dpy, top, XInternAtom(dpy, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
                           (unsigned char *)d, n);
    free(d);
}
static void ui_title(void)
{
    char t[300]; struct sv *s = sv_cur();
    snprintf(t, sizeof t, _("Sun Ray DTU emulator — %s"), s ? s->host : srvname);
    {   XTextProperty tp; char *l = t;
        if (Xutf8TextListToTextProperty(dpy, &l, 1, XUTF8StringStyle, &tp) == Success) { XSetWMName(dpy, top, &tp); XFree(tp.value); }
        XChangeProperty(dpy, top, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False), 8,
                        PropModeReplace, (unsigned char *)t, strlen(t));
    }
}

/* ---------- bars ---------- */
static void menubar_draw(void)
{
    int i, x = 6;
    if (!ui) return;
    XSetForeground(dpy, ugc, px_bar); XFillRectangle(dpy, top, ugc, 0, 0, tw, MH);
    XSetForeground(dpy, ugc, px_line); XDrawLine(dpy, top, ugc, 0, MH - 1, tw, MH - 1);
    for (i = 0; i < NMB; i++) {
        const char *s = mb_title(i);
        mbx[i] = x;
        if (mb_cur == i) { XSetForeground(dpy, ugc, px_hlbg); XFillRectangle(dpy, top, ugc, x - 6, 0, textw(s) + 12, MH - 1); }
        text(tdraw, mb_cur == i ? &c_hl : &c_text, x, (MH - fh) / 2, s);
        x += textw(s) + 12;
    }
    mbx[NMB] = x;
}
/* the DTU codes page (tools/srss-client/doc/dtu-codes.ru|en.html, the language of the window) in
   the browser of this computer, at the code (0: the top). The directory: SR_DOC_DIR (the launcher),
   else next to the sources as seen from the binary (build/srss-client/bin -> tools/srss-client/doc) */
static void doc_open(int code)
{
    char d[PATH_MAX], f[PATH_MAX + 64], u[PATH_MAX + 80]; const char *e = getenv("SR_DOC_DIR"); ssize_t k;
    if (e && *e) snprintf(d, sizeof d, "%s", e);
    else if ((k = readlink("/proc/self/exe", d, sizeof d - 1)) > 0) {
        char *sl; d[k] = 0;
        if ((sl = strrchr(d, '/'))) *sl = 0;
        strncat(d, "/../../../tools/srss-client/doc", sizeof d - strlen(d) - 1);
    } else snprintf(d, sizeof d, ".");
    snprintf(f, sizeof f, "%s/dtu-codes.%s.html", d, ru ? "ru" : "en");
    if (!realpath(f, u)) { ui_msg(_("No page %s"), f); return; }
    snprintf(f, sizeof f, "file://%s%s", u, code ? "#c" : "");
    if (code) snprintf(f + strlen(f), sizeof f - strlen(f), "%d", code);
    {   pid_t p = fork();                    /* the browser apart from the window (double fork: no zombie) */
        if (p == 0) {
            if (fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", f, (char *)0); _exit(127); }
            _exit(0);
        }
        if (p > 0) waitpid(p, 0, 0);
    }
    ui_msg(_("Opening %s"), f);
}
static const char *mb_title(int i)
{
    return i == 0 ? _("Server") : i == 1 ? _("Keyboard") : i == 2 ? _("Storage") :
           i == 3 ? _("Cards") : i == 4 ? "RS-232" : i == 5 ? _("Display") : "?";
}
static void sb_hit(int x0, int x1, int kind)
{
    if (nhit < 8) { hits[nhit].x0 = x0; hits[nhit].x1 = x1; hits[nhit++].kind = kind; }
}
static void sb_item_bg(int x0, int x1, int kind)  /* hover: a light frame */
{
    if (hover != kind) return;
    XSetForeground(dpy, ugc, px_menu); XFillRectangle(dpy, top, ugc, x0, th - SH + 2, x1 - x0, SH - 4);
    XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, top, ugc, x0, th - SH + 2, x1 - x0 - 1, SH - 5);
}
/* the status bar: icons at the left (the server, the display, the drives, RS-232, the card; the
   names and numbers — in their tooltips), then a separator and the text: the DTU code, the messages */
static void ui_status_redraw(void)
{
    int y, x, i, w, any = 0, ty; char l[40];
    if (!ui) return;
    y = th - SH; ty = y + (SH - fh) / 2; nhit = 0;
    XSetForeground(dpy, ugc, px_bar); XFillRectangle(dpy, top, ugc, 0, y, tw, SH);
    XSetForeground(dpy, ugc, px_line); XDrawLine(dpy, top, ugc, 0, y, tw, y);
    x = 2;
    /* the server: green — connected, orange — connecting, red — not */
    w = 6 + 12 + 6;
    sb_item_bg(x, x + w, H_SRV);
    icon(top, &ico_server, x + 6, y + (SH - 16) / 2, act || mock ? px_green : tconnecting ? px_orange : px_red);
    sb_hit(x, x + w, H_SRV);
    x += w + 2;
    /* the display: orange — the session has another resolution than the window */
    w = 6 + 18 + 6;
    sb_item_bg(x, x + w, H_RES);
    icon(top, &ico_display, x + 6, y + (SH - 14) / 2, sess_w ? px_orange : px_blue);
    sb_hit(x, x + w, H_RES);
    x += w + 2;
    /* the drives and folders: blinking green — transfers, orange — a folder syncing; the number passed */
    for (i = 0; i < nud; i++) any += uds[i].passed;
    snprintf(l, sizeof l, "%d", any);
    w = 6 + 22 + (any ? 4 + textw_f(ufs, l) : 0) + 6;
    sb_item_bg(x, x + w, H_USB);
    {   int a = ACT_IDLE;
        for (i = 0; i < nud; i++) if (uds[i].passed && uds[i].act > a) a = uds[i].act;
        icon(top, &ico_flash, x + 6, y + (SH - 12) / 2, usb_in < 0 && !mock ? px_line :
             a && blink ? (a == ACT_IO ? px_green : px_orange) : any ? px_blue : px_grey);
    }
    if (any) text_s(tdraw, &c_text, x + 6 + 26, y + (SH - fsh) / 2, l);
    sb_hit(x, x + w, H_USB);
    x += w + 2;
    /* RS-232: the DE-9 of the terminal — light: off, blue: a port chosen, orange: TCP not connected */
    w = 6 + 28 + 6;
    sb_item_bg(x, x + w, H_SER);
    icon(top, &ico_rs232, x + 6, y + (SH - 12) / 2, usb_in < 0 && !mock ? px_line : !ser_cur[0] ? px_line :
         !strncmp(ser_cur, "tcp:", 4) && !ser_tcp_up ? px_orange : px_blue);
    sb_hit(x, x + w, H_SER);
    x += w + 2;
    /* the card: blue — a physical one in a reader */
    w = 6 + 20 + 6;
    sb_item_bg(x, x + w, H_CARD);
    icon(top, card_in ? &ico_cardin : &ico_cardout, x + 6, y + (SH - 13) / 2, card_rdr >= 0 ? px_blue : px_grey);
    sb_hit(x, x + w, H_CARD);
    x += w + 2;
    if (mic_live) {                          /* the session records: red — this computer's sound, grey — silence */
        w = 6 + 10 + 6;
        sb_item_bg(x, x + w, H_MIC);
        icon(top, &ico_mic, x + 6, y + (SH - 16) / 2, mic_on && mic_fd >= 0 ? px_red : px_grey);
        sb_hit(x, x + w, H_MIC);
        x += w + 2;
    }
    x += 4;
    XSetForeground(dpy, ugc, px_line); XDrawLine(dpy, top, ugc, x, y + 5, x, y + SH - 5);
    x += 8;
    if (dtu_shown) {                         /* the DTU's OSD code: hover — what, click — the page */
        char e[40];
        snprintf(e, sizeof e, _("Error %d D"), dtu_shown);
        w = textw(e) + 12;
        sb_item_bg(x - 6, x - 6 + w, H_CODE);
        text(tdraw, &c_err, x, ty, e);
        sb_hit(x - 6, x - 6 + w, H_CODE);
        x += w + 4;
    }
    if (msg[0]) {
        XRectangle rc; rc.x = x; rc.y = y; rc.width = tw - 4 > x ? tw - 4 - x : 0; rc.height = SH;
        XftDrawSetClipRectangles(tdraw, 0, 0, &rc, 1);
        text(tdraw, msg_warn ? &c_err : &c_msg, x, ty, msg);
        XftDrawSetClip(tdraw, 0);
    }
}
static void ui_msg(const char *f, ...)
{
    va_list ap; va_start(ap, f);
    if (msg[0] && msg_warn && now() - msg_t < 10) {   /* a warning on: this one after it */
        vsnprintf(msg_next, sizeof msg_next, f, ap); va_end(ap);
        fprintf(stderr, "status (after the warning): %s\n", msg_next);
        return;
    }
    vsnprintf(msg, sizeof msg, f, ap); va_end(ap);
    msg_t = now(); msg_warn = 0; fprintf(stderr, "status: %s\n", msg);
    ui_status_redraw();
}
static void ui_warn(const char *f, ...)
{
    va_list ap; va_start(ap, f); vsnprintf(msg, sizeof msg, f, ap); va_end(ap);
    msg_t = now(); msg_warn = 1; msg_next[0] = 0; fprintf(stderr, "status (warning): %s\n", msg);
    ui_status_redraw();
}

/* ---------- tooltips (status bar) ---------- */
static int tip_lines(int kind, char l[][200], int *bold)
{
    int n = 0, i; char sz[40]; struct sv *s = sv_cur();
    *bold = 1;
    if (kind == H_SRV) {
        if (!s) {
            snprintf(l[n++], 200, "%s", srvname);
            snprintf(l[n++], 200, "%s", _("No announcement from this server (224.101.101.101:7009)"));
        } else {
            snprintf(l[n++], 200, "%s  ·  %s", s->host, s->addr);
            for (i = 0; i < s->nif; i++) snprintf(l[n++], 200, _("Interface %s"), s->ifs[i]);
            snprintf(l[n++], 200, _("Sessions: %d, idle: %d"), s->sessions, s->idles);
            snprintf(l[n++], 200, _("Load %.2f, %d CPU × %d MHz"), s->load, s->cpus, s->clock);
            snprintf(l[n++], 200, _("Up %ld h %02ld min"), s->up / 3600, s->up / 60 % 60);
            snprintf(l[n++], 200, _("Announced %.0f s ago"), now() - s->seen);
        }
        snprintf(l[n++], 200, _("Terminal (pseudo-MAC %s): %s"), mac(), act || mock ? _("connected") : _("connecting…"));
    } else if (kind == H_SER) {
        snprintf(l[n++], 200, "%s", _("RS-232 of the terminal (its port on the server: $UTDEVROOT/dev/term/a)"));
        if (usb_in < 0 && !mock) snprintf(l[n++], 200, "%s", _("The port needs srusb (it is off)"));
        else if (!ser_cur[0]) snprintf(l[n++], 200, "%s", _("Off"));
        else if (ser_ptyp[0]) snprintf(l[n++], 200, _("Pseudo-terminal %s (link %s)"), ser_ptyp, folder_short(ser_ptyl));
        else if (!strncmp(ser_cur, "tcp:", 4))
            snprintf(l[n++], 200, ser_tcp_up ? _("TCP %s: connected") : _("TCP %s: not connected (again every 3 s)"), ser_cur + 4);
        else snprintf(l[n++], 200, "%s", ser_label(ser_cur));
        snprintf(l[n++], 200, "%s", _("Click: choose the port"));
        *bold = 0;
    } else if (kind == H_RES) {
        snprintf(l[n++], 200, _("Resolution %dx%d"), W, H);
        if (sess_w) {
            snprintf(l[n++], 200, _("The session: %dx%d (started with another resolution)"), sess_w, sess_h);
            snprintf(l[n++], 200, "%s", _("The rest of the screen is black"));
        }
        snprintf(l[n++], 200, "%s", _("A session keeps the resolution it started with;"));
        snprintf(l[n++], 200, "%s", _("a new one applies after logout. Click: choose"));
    } else if (kind == H_USB) {
        if (!nud && !nfo) { snprintf(l[n++], 200, "%s", _("No USB drives on this computer")); *bold = 0; }
        for (i = 0; i < nud && n < 18; i++) {
            fmt_size(uds[i].size, sz, sizeof sz);
            if (!strcmp(uds[i].kind, "dir")) continue;      /* folders: below */
            snprintf(l[n++], 200, "%s%s — %s%s", uds[i].name, !strcmp(uds[i].kind, "cd") ? " (CD/DVD)" : "",
                     uds[i].passed ? _("in the session") : _("on this computer"),
                     uds[i].passed && uds[i].drain ? _(": waiting until the session has written everything — do not unplug") :
                     uds[i].passed && uds[i].act == ACT_IO ? _(": transfers") : "");
            snprintf(l[n++], 200, "    %s, %s", uds[i].model[0] ? uds[i].model : uds[i].vp, sz);
            snprintf(l[n++], 200, _("    serial %s  ·  %s"), uds[i].serial[0] ? uds[i].serial : "—", uds[i].vp);
        }
        for (i = 0; i < nfo && n < 17; i++) {
            const char *as[] = { "", _(": transfers"),
                _(": the session's changes are being written to the folder"),
                _(": being plugged in again (the folder has changed)") };
            struct ud *u = folder_ud(i);
            if (u && u->passed) {
                fmt_size(u->size, sz, sizeof sz);
                snprintf(l[n++], 200, _("%s (folder) — in the session%s"), folder_show(i),
                         u->drain ? _(": given back once the session has written everything") : as[u->act & 3]);
                snprintf(l[n++], 200, _("    serial %s  ·  volume %s"), fos[i].serial, sz);
            } else {
                snprintf(l[n++], 200, _("%s (folder) — %s"), folder_show(i),
                         folder_ok(i) ? _("on this computer") : _("no such folder"));
                snprintf(l[n++], 200, _("    serial %s"), fos[i].serial);
            }
        }
    } else if (kind == H_CODE) {
        snprintf(l[n++], 200, _("DTU code %d D"), dtu_shown);
        snprintf(l[n++], 200, "%s", dtu_shown == 22 ? _("The server refuses the connection: Sun Ray services do not listen on 7009") :
                 dtu_shown == 27 ? _("No server answers: no route, a timeout or an unknown name") :
                 dtu_shown == 24 ? _("The server has dropped the connection: connecting again") :
                 dtu_shown == 26 ? _("Connected, the session draws nothing (no X server for it?)") :
                 dtu_shown == 6 ? _("The server denies this terminal or card access") : "");
        snprintf(l[n++], 200, "%s", _("Click: what to check on the server and here"));
    } else if (kind == H_MIC) {
        snprintf(l[n++], 200, "%s", _("The session records sound"));
        snprintf(l[n++], 200, "%s", !mic_on ? _("Silence: the microphone of this computer is off (menu Server)") :
                 mic_fd < 0 ? _("Silence: no sound from this computer (parec, SR_MIC)") :
                 _("From the microphone of this computer"));
        snprintf(l[n++], 200, _("To %s:%u"), inet_ntoa(mic_to.sin_addr), ntohs(mic_to.sin_port));
    } else if (kind == H_CARD) {
        int c = card_cur();
        if (!card_in) { snprintf(l[n++], 200, "%s", _("No card in the terminal")); *bold = 0; }
        else if (card_rdr >= 0) {
            snprintf(l[n++], 200, _("Physical card: %s"), rds[card_rdr].name);
            snprintf(l[n++], 200, "%s.%s", CARD, CARDID);
            snprintf(l[n++], 200, "ATR %s", rds[card_rdr].atr);
            snprintf(l[n++], 200, "%s", rdr_pass() ? _("as is: the server reads the card itself")
                                                   : _("adapted: the number read here, the card stays free"));
        } else {
            snprintf(l[n++], 200, _("Virtual card%s%s"), c >= 0 && cds[c].name[0] ? ": " : "", c >= 0 ? cds[c].name : "");
            snprintf(l[n++], 200, "%s.%s", CARD, CARDID);
            snprintf(l[n++], 200, "%s", card_emul ? _("the server reads it (ATR, APDU)") : _("the token is stated directly"));
        }
    }
    return n;
}
static void tip_hide(void)
{
    if (!tip) return;
    XftDrawDestroy(tipd); XDestroyWindow(dpy, tip); tip = 0; tip_kind = -1;
}
/* a detail line of a tooltip (not the name of an item): smaller and more to the right — indented
   by 4 spaces in tip_lines, or any but the first (the title) where the tooltip is about one thing */
static const char *tip_det(int kind, int i, int bold, const char *s, int *det)
{
    if (!strncmp(s, "    ", 4)) { *det = 1; return s + 4; }
    *det = kind != H_USB && bold && i > 0;
    return s;
}
#define TIP_DX 22                           /* x of the details (the names: 10) */
static void tip_show(int kind)
{
    char l[20][200]; int n, i, w = 0, h = 12, x = 0, rx, ry, bold, det; Window ch; XSetWindowAttributes wa;
    tip_hide();
    n = tip_lines(kind, l, &bold);
    for (i = 0; i < n; i++) {
        const char *t = tip_det(kind, i, bold, l[i], &det);
        int tw_ = det ? TIP_DX + textw_f(ufs, t) : 10 + textw(t);
        if (tw_ > w) w = tw_;
        h += det ? fsh + 3 : fh + 3;
    }
    w += 10;
    for (i = 0; i < nhit; i++) if (hits[i].kind == kind) x = hits[i].x0;
    XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), x, th - SH, &rx, &ry, &ch);
    {   int r; XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), tw, 0, &r, &i, &ch);
        if (rx + w > r) rx = r - w; }
    wa.override_redirect = True; wa.background_pixel = px_tip; wa.event_mask = ExposureMask;
    tip = XCreateWindow(dpy, DefaultRootWindow(dpy), rx, ry - h - 4, w, h, 1, depth, InputOutput, vis,
                        CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
    XSetWindowBorder(dpy, tip, px_line);
    tipd = XftDrawCreate(dpy, tip, vis, DefaultColormap(dpy, DefaultScreen(dpy)));
    tip_kind = kind;
    XMapRaised(dpy, tip);
}
static void tip_draw(void)
{
    char l[20][200]; int n, i, bold, det, y;
    if (!tip) return;
    XClearWindow(dpy, tip);
    n = tip_lines(tip_kind, l, &bold);
    for (i = 0, y = 6; i < n; i++) {
        const char *t = tip_det(tip_kind, i, bold, l[i], &det);
        if (det) { text_s(tipd, &c_dim, TIP_DX, y, t); y += fsh + 3; }
        else { text(tipd, bold || i ? &c_text : &c_dim, 10, y, t); y += fh + 3; }
    }
}

/* ---------- popups ---------- */
static int item_y(struct pop *p, int i)
{
    int y = 4, k;
    for (k = 0; k < i; k++) y += p->it[k].fl & F_SEP ? 9 : p->it[k].fl & F_HDR ? fsh + 8 : IH;
    return y;
}
static void pop_draw(struct pop *p)
{
    int i, y;
    XSetForeground(dpy, ugc, px_menu); XFillRectangle(dpy, p->w, ugc, 0, 0, p->wd, p->ht);
    XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, p->w, ugc, 0, 0, p->wd - 1, p->ht - 1);
    for (i = 0; i < p->n; i++) {
        struct mi *m = &p->it[i]; XftColor *c = m->fl & F_DIS ? &c_dim : &c_text;
        y = item_y(p, i);
        if (m->fl & F_SEP) { XSetForeground(dpy, ugc, px_line); XDrawLine(dpy, p->w, ugc, 8, y + 4, p->wd - 8, y + 4); continue; }
        if (m->fl & F_HDR) { text_s(p->d, &c_dim, 10, y + 5, m->text); continue; }
        if (i == p->sel && !(m->fl & F_DIS)) {
            XSetForeground(dpy, ugc, px_hlbg); XFillRectangle(dpy, p->w, ugc, 2, y, p->wd - 4, IH); c = &c_hl;
        }
        if (m->fl & (F_CHK | F_RAD)) {
            XSetForeground(dpy, ugc, i == p->sel && !(m->fl & F_DIS) ? px_white : px_grey);
            if (m->fl & F_RAD) {
                XDrawArc(dpy, p->w, ugc, 8, y + (IH - 11) / 2, 11, 11, 0, 360 * 64);
                if (m->fl & F_ON) XFillArc(dpy, p->w, ugc, 11, y + (IH - 11) / 2 + 3, 6, 6, 0, 360 * 64);
            } else {
                XDrawRectangle(dpy, p->w, ugc, 8, y + (IH - 11) / 2, 10, 10);
                if (m->fl & F_ON) {
                    XPoint t[3]; t[0].x = 10; t[0].y = y + IH / 2; t[1].x = 13; t[1].y = y + IH / 2 + 3;
                    t[2].x = 17; t[2].y = y + IH / 2 - 3;
                    XSetLineAttributes(dpy, ugc, 2, LineSolid, CapRound, JoinRound);
                    XDrawLines(dpy, p->w, ugc, t, 3, CoordModeOrigin);
                    XSetLineAttributes(dpy, ugc, 0, LineSolid, CapButt, JoinMiter);
                }
            }
        }
        text(p->d, c, 26, y + (IH - fh) / 2, m->text);
        if (m->key[0]) text(p->d, i == p->sel && !(m->fl & F_DIS) ? &c_hl : &c_dim, p->wd - 12 - textw(m->key), y + (IH - fh) / 2, m->key);
        if (m->fl & F_SUB) {
            XPoint t[3]; int cx = p->wd - 14, cy = y + IH / 2;
            t[0].x = cx; t[0].y = cy - 4; t[1].x = cx + 5; t[1].y = cy; t[2].x = cx; t[2].y = cy + 4;
            XSetForeground(dpy, ugc, i == p->sel ? px_white : px_grey);
            XFillPolygon(dpy, p->w, ugc, t, 3, Convex, CoordModeOrigin);
        }
    }
}
static void pop_close(int from)
{
    while (npop > from) {
        struct pop *p = &pops[--npop];
        XftDrawDestroy(p->d); XDestroyWindow(dpy, p->w);
    }
    if (!npop) {
        XUngrabPointer(dpy, CurrentTime); XUngrabKeyboard(dpy, CurrentTime);
        if (mb_cur >= 0) { mb_cur = -1; menubar_draw(); }
    }
}
static void pop_size(struct pop *p)
{
    int i, w = 120;
    for (i = 0; i < p->n; i++) {
        int k = 26 + textw(p->it[i].text) + 24 + (p->it[i].key[0] ? textw(p->it[i].key) + 24 : 0);
        if (p->it[i].fl & F_HDR) k = 20 + textw_f(ufs, p->it[i].text);
        if (k > w) w = k;
    }
    p->wd = w; p->ht = item_y(p, p->n) + 4;
}
/* open menu m at root x, y (lev: 0 the first; up: open above y, within the window) */
static void pop_open(int m, int arg, int x, int y, int lev, int up)
{
    struct pop *p; XSetWindowAttributes wa; int sw = DisplayWidth(dpy, DefaultScreen(dpy)),
        sh = DisplayHeight(dpy, DefaultScreen(dpy));
    pop_close(lev); tip_hide();
    if (lev >= 4) return;
    if (!lev) {                              /* the session must not see the keys of the menu */
        if (nkeys || shiftmask) { nkeys = 0; shiftmask = 0; if (act) send_kbd(); }
        if (buttons && act) { buttons = 0; send_mouse(); }
    }
    if (m == M_CARDS || m == M_DEL) cards_load();    /* another window may have changed the list */
    p = &pops[lev]; memset(p, 0, sizeof *p);
    p->menu = m; p->arg = arg; p->sel = -1; p->n = menu_build(m, arg, p->it);
    pop_size(p);
    if (up) {
        int rx, ry; Window ch;
        XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), tw, 0, &rx, &ry, &ch);
        y -= p->ht;
        if (x + p->wd > rx) x = rx - p->wd;
    }
    if (lev && x + p->wd > sw) x = pops[lev - 1].x - p->wd + 3;   /* a submenu: left of its parent */
    if (x + p->wd > sw) x = sw - p->wd;
    if (y + p->ht > sh) y = sh - p->ht;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    p->x = x; p->y = y;
    wa.override_redirect = True; wa.background_pixel = px_menu; wa.event_mask = ExposureMask;
    p->w = XCreateWindow(dpy, DefaultRootWindow(dpy), x, y, p->wd, p->ht, 0, depth, InputOutput, vis,
                         CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
    p->d = XftDrawCreate(dpy, p->w, vis, DefaultColormap(dpy, DefaultScreen(dpy)));
    XMapRaised(dpy, p->w);
    npop = lev + 1;
    if (!lev) {
        XGrabPointer(dpy, top, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        XGrabKeyboard(dpy, top, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    }
}
static void menus_refresh(void)             /* contents changed (a drive, a card, a server): rebuild */
{
    int i;
    for (i = 0; i < npop; i++) {
        struct pop *p = &pops[i];
        p->n = menu_build(p->menu, p->arg, p->it);
        if (p->sel >= p->n) p->sel = -1;
        pop_size(p); XResizeWindow(dpy, p->w, p->wd, p->ht); pop_draw(p);
    }
    if (tip) { tip_show(tip_kind); }
}
static int pop_at(int rx, int ry, int *item)
{
    int i, k;
    for (i = npop - 1; i >= 0; i--) {
        struct pop *p = &pops[i];
        if (rx < p->x || rx >= p->x + p->wd || ry < p->y || ry >= p->y + p->ht) continue;
        *item = -1;
        for (k = 0; k < p->n; k++) {
            int y = p->y + item_y(p, k), h = item_y(p, k + 1) - item_y(p, k);
            if (ry >= y && ry < y + h) { *item = k; break; }
        }
        return i;
    }
    return -1;
}
static void pop_select(int lev, int k)
{
    struct pop *p = &pops[lev];
    if (k >= 0 && (p->it[k].fl & (F_SEP | F_DIS | F_HDR))) k = -1;
    if (p->sel == k) return;
    p->sel = k; pop_draw(p);
    if (npop > lev + 1 && (k < 0 || !(p->it[k].fl & F_SUB) || pops[lev + 1].menu != p->it[k].arg)) pop_close(lev + 1);
    if (k >= 0 && (p->it[k].fl & F_SUB) && npop == lev + 1)
        pop_open(p->it[k].arg, 0, p->x + p->wd - 3, p->y + item_y(p, k) - 4, lev + 1, 0);
}

/* ---------- dialogs ---------- */
static int u8next(const char *t, int i) { if (t[i]) i++; while ((t[i] & 0xc0) == 0x80) i++; return i; }
static int u8prev(const char *t, int i) { if (i > 0) i--; while (i > 0 && (t[i] & 0xc0) == 0x80) i--; return i; }
static int dlg_pos(void)
{
    int l = strlen(dlg.text);
    if (dlg.tail > l) dlg.tail = l;
    return l - dlg.tail;
}
static int dlg_max(void) { return dlg.kind == D_DIR || dlg.kind == D_SERIAL ? 190 : 60; }
static int dlg_ins(const char *t, int n)          /* at the cursor; 0: no room */
{
    int l = strlen(dlg.text), p = dlg_pos();
    if (l + n >= dlg_max()) return 0;
    memmove(dlg.text + p + n, dlg.text + p, l - p + 1); memcpy(dlg.text + p, t, n);
    return 1;
}
static void dlg_draw(void)
{
    int i, y = 14, bw = 104;
    XSetForeground(dpy, ugc, px_menu); XFillRectangle(dpy, dlg.w, ugc, 0, 0, dlg.wd, dlg.ht);
    XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, dlg.w, ugc, 0, 0, dlg.wd - 1, dlg.ht - 1);
    for (i = 0; i < 3; i++) if (dlg.line[i][0]) { text(dlg.d, &c_text, 16, y, dlg.line[i]); y += fh + 4; }
    if (dlg.kind == D_NEWCARD || dlg.kind == D_SERVER || dlg.kind == D_COPYCARD || dlg.kind == D_DIR || dlg.kind == D_SERIAL) {
        int av = dlg.wd - 44, pos = dlg_pos(), e; char b[200];
        if (dlg.s0 > pos) dlg.s0 = pos;                  /* shown: from s0, the cursor in the field */
        for (;;) {
            memcpy(b, dlg.text + dlg.s0, pos - dlg.s0); b[pos - dlg.s0] = 0;
            if (dlg.s0 >= pos || textw(b) <= av) break;
            dlg.s0 = u8next(dlg.text, dlg.s0);
        }
        snprintf(b, sizeof b, "%s", dlg.text + dlg.s0); e = strlen(b);
        while (e > pos - dlg.s0 && textw(b) > av) { e = u8prev(b, e); b[e] = 0; }   /* the end: cut */
        y += 4; dlg.fy = y;
        XSetForeground(dpy, ugc, px_white); XFillRectangle(dpy, dlg.w, ugc, 16, y, dlg.wd - 32, fh + 8);
        XSetForeground(dpy, ugc, px_blue); XDrawRectangle(dpy, dlg.w, ugc, 16, y, dlg.wd - 33, fh + 7);
        text(dlg.d, &c_text, 21, y + 4, b);
        b[pos - dlg.s0] = 0;
        XFillRectangle(dpy, dlg.w, ugc, 22 + textw(b), y + 4, 1, fh);
    }
    for (i = 0; i < (dlg.kind == D_INFO ? 1 : 2); i++) {
        const char *s = i == 0 ? (dlg.kind == D_DELCARD ? _("Destroy") :
                                  dlg.kind == D_NEWCARD || dlg.kind == D_COPYCARD ? _("Create") :
                                  dlg.kind == D_SERVER ? _("Connect") :
                                  dlg.kind == D_DIR ? _("Pass") :
                                  dlg.kind == D_SERIAL ? _("Add") : "OK")
                               : _("Cancel");
        int x = dlg.wd - 16 - (i + 1) * bw - i * 8, yb = dlg.ht - 14 - (fh + 10);
        dlg.bx[i] = x;
        XSetForeground(dpy, ugc, i == 0 ? px_hlbg : px_bar); XFillRectangle(dpy, dlg.w, ugc, x, yb, bw, fh + 10);
        XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, dlg.w, ugc, x, yb, bw - 1, fh + 9);
        text(dlg.d, i == 0 ? &c_hl : &c_text, x + (bw - textw(s)) / 2, yb + 5, s);
    }
}
/* a dialog window: managed by the window manager (other programs stay reachable), over the
   emulator's window and modal to it only (ui_event: its input is ignored meanwhile); the size fixed,
   closing it with the title bar — Cancel. The keyboard focus — on the first Expose (dlg_focus) */
static Window dlg_window(int x, int y, int w, int h, const char *title)
{
    XSetWindowAttributes wa; XSizeHints sz; Window d; Atom t[2];
    wa.background_pixel = px_menu;
    wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask;
    d = XCreateWindow(dpy, DefaultRootWindow(dpy), x, y, w, h, 0, depth, InputOutput, vis, CWBackPixel | CWEventMask, &wa);
    XSetTransientForHint(dpy, d, top);
    t[0] = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
    XChangeProperty(dpy, d, XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)t, 1);
    t[0] = XInternAtom(dpy, "_NET_WM_STATE_MODAL", False);
    XChangeProperty(dpy, d, a_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)t, 1);
    sz.flags = PPosition | PMinSize | PMaxSize; sz.x = x; sz.y = y;
    sz.min_width = sz.max_width = w; sz.min_height = sz.max_height = h;
    XSetWMNormalHints(dpy, d, &sz);
    Xutf8SetWMProperties(dpy, d, title, title, 0, 0, 0, 0, 0);
    XSetWMProtocols(dpy, d, &a_del, 1);
    XMapRaised(dpy, d);
    return d;
}
static void dlg_focus(Window w)               /* viewable now: the keys come here */
{
    XSetInputFocus(dpy, w, RevertToParent, CurrentTime);
}
static const char *dlg_title(int kind)
{
    switch (kind) {
    case D_NEWCARD: return _("New virtual card");
    case D_DELCARD: return _("Destroy a virtual card");
    case D_SERVER: return _("Another server");
    case D_COPYCARD: return _("A copy of the card");
    case D_DIR: return _("Pass a folder");
    case D_SERIAL: return _("Add a port");
    }
    return _("Sun Ray DTU emulator");
}
static void dlg_open(int kind, int arg, const char *l1, const char *l2, const char *l3)
{
    int x, y, w = 440, i, rx, ry; Window ch; const char *ls[3];
    if (dlg.open) return;
    pop_close(0); tip_hide();
    memset(&dlg, 0, sizeof dlg);
    dlg.kind = kind; dlg.arg = arg;
    ls[0] = l1; ls[1] = l2; ls[2] = l3;
    for (i = 0; i < 3; i++) if (ls[i]) { snprintf(dlg.line[i], sizeof dlg.line[i], "%s", ls[i]); if (textw(ls[i]) + 32 > w) w = textw(ls[i]) + 32; }
    dlg.wd = w; dlg.ht = 14 + 3 * (fh + 4) + (kind != D_INFO && kind != D_DELCARD ? fh + 16 : 0) + fh + 10 + 28;
    XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), 0, 0, &rx, &ry, &ch);
    x = rx + (tw - dlg.wd) / 2; y = ry + (th - dlg.ht) / 3;
    dlg.w = dlg_window(x, y, dlg.wd, dlg.ht, dlg_title(kind));
    dlg.d = XftDrawCreate(dpy, dlg.w, vis, DefaultColormap(dpy, DefaultScreen(dpy)));
    if (nkeys || shiftmask) { nkeys = 0; shiftmask = 0; if (act) send_kbd(); }
    if (xim) dlg.ic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                                XNClientWindow, dlg.w, XNFocusWindow, dlg.w, (char *)0);
    if (dlg.ic) XSetICFocus(dlg.ic);
    dlg.open = 1;
}
/* a folder as a flash drive of the session (srusb: dir PATH) */
static void dir_pass(const char *t)
{
    char p[600]; const char *h = getenv("HOME"); int n;
    if (t[0] == '~' && (t[1] == '/' || !t[1]) && h) n = snprintf(p, sizeof p, "%s%s", h, t + 1);
    else n = snprintf(p, sizeof p, "%s", t);
    if (n >= (int)sizeof p) {                /* a folder list line, a command: not cut */
        ui_msg(_("The folder path is too long (%d bytes, at most %d)"),
               n, (int)sizeof p - 1);
        return;
    }
    conf_set("folder", p);
    folder_add(p);
    if (mock) {
        struct ud *u = &uds[nud < 32 ? nud++ : 31]; const char *b = strrchr(p, '/');
        memset(u, 0, sizeof *u); snprintf(u->sys, sizeof u->sys, "dir%d", nud); strcpy(u->kind, "dir");
        strcpy(u->vp, "folder"); strcpy(u->serial, "SRDIR0123456789ABCDE"); u->passed = 1; u->size = 2164293632ULL;
        snprintf(u->name, sizeof u->name, "%s", b && b[1] ? b + 1 : p); snprintf(u->path, sizeof u->path, "%s", p);
        ui_msg(_("Folder %s: in the session as a flash drive"), u->name);
        menus_refresh();
    } else usb_cmd("dir %s", p);
}
/* the folder is chosen in the dialog of zenity (a child: the window keeps working); without
   zenity — the path is typed (D_DIR) */
static int pick_fd = -1; static pid_t pick_pid; static char pick_buf[1024]; static int pick_n;
static void dir_dialog(void)
{
    char v[600], start[620]; int po[2];
    if (pick_fd >= 0) return;
    if (!conf_get("folder", v, sizeof v)) snprintf(v, sizeof v, "%s", getenv("HOME") ? getenv("HOME") : "/");
    snprintf(start, sizeof start, "%s/", v);
    if (pipe(po)) return;
    if (!(pick_pid = fork())) {
        dup2(po[1], 1); close(po[0]); close(po[1]);
        if (ConnectionNumber(dpy) > 2) close(ConnectionNumber(dpy));
        /* its own dialog on our DISPLAY: through xdg-desktop-portal (GTK4) it would be shown by the
           portal of the desktop session, on another display or desktop */
        setenv("GDK_DEBUG", "no-portals", 1); setenv("GTK_USE_PORTAL", "0", 1);
        execlp("zenity", "zenity", "--file-selection", "--directory", "--filename", start, "--title",
               _("A folder as a flash drive of the session"), (char *)0);
        _exit(127);
    }
    close(po[1]);
    if (pick_pid < 0) { close(po[0]); return; }
    pick_fd = po[0]; pick_n = 0;
    fcntl(pick_fd, F_SETFD, FD_CLOEXEC);
}
static void dir_pick_read(void)
{
    int n = read(pick_fd, pick_buf + pick_n, sizeof pick_buf - 1 - pick_n), st = 0;
    if (n > 0) { pick_n += n; return; }
    close(pick_fd); pick_fd = -1;
    waitpid(pick_pid, &st, 0);
    pick_buf[pick_n] = 0; pick_buf[strcspn(pick_buf, "\n")] = 0;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 127) {            /* no zenity: type the path */
        char v[200];
        dlg_open(D_DIR, 0, _("A folder of this computer as a flash drive of the session."),
                 _("Changes in the session come back to the folder. Path:"), 0);
        if (!conf_get("folder", v, sizeof v)) strcpy(v, "~/");
        snprintf(dlg.text, sizeof dlg.text, "%s", v);
    } else if (WIFEXITED(st) && !WEXITSTATUS(st) && pick_buf[0]) dir_pass(pick_buf);
}
static void dlg_close(int ok)
{
    int kind = dlg.kind, arg = dlg.arg; char t[200];
    snprintf(t, sizeof t, "%s", dlg.text);
    if (dlg.ic) XDestroyIC(dlg.ic);
    XftDrawDestroy(dlg.d); XDestroyWindow(dpy, dlg.w);
    dlg.open = 0;
    if (!ok) return;
    if (kind == D_NEWCARD || kind == D_COPYCARD) {
        char l1[300], l3[300];
        if (kind == D_NEWCARD) card_new(arg, t);
        else { char tok[200]; snprintf(tok, sizeof tok, "%s.%s", rds[arg].type, rds[arg].id); card_add(tok, t); }
        snprintf(l1, sizeof l1, _("Card %s created: %s"), t[0] ? t : "", cds[ncd - 1].tok);
        snprintf(l3, sizeof l3, _("Register on the server: token %s"), cds[ncd - 1].tok);
        ui_msg(_("Card created: %s (the token is in the clipboard)"), cds[ncd - 1].tok);
        dlg_open(D_INFO, 0, l1, _("The token is in the clipboard. Register it for a user:"), l3);
    } else if (kind == D_DELCARD) card_delete(arg);
    else if (kind == D_SERVER && t[0]) leave(1, t);
    else if (kind == D_DIR && t[0]) dir_pass(t);
    else if (kind == D_SERIAL && t[0]) ser_hand_add(t);
    ui_status_redraw();
}
/* paste into the text: CLIPBOARD (Ctrl+V, Shift+Insert; empty — PRIMARY) or PRIMARY (the middle
   button); the answer — SelectionNotify to the dialog (dlg_paste) */
static void dlg_paste_req(Atom sel)
{
    if (dlg.kind == D_INFO || dlg.kind == D_DELCARD) return;
    XConvertSelection(dpy, sel, XInternAtom(dpy, "UTF8_STRING", False), XInternAtom(dpy, "SRCLIENT_DLG", False),
                      dlg.w, CurrentTime);
}
static void dlg_paste(XSelectionEvent *s)
{
    Atom ty; int fmt; unsigned long nit = 0, rest, i; unsigned char *d = 0; int k;
    if (s->property != None && XGetWindowProperty(dpy, dlg.w, s->property, 0, 16384, True, AnyPropertyType,
                                                  &ty, &fmt, &nit, &rest, &d) == Success && d && fmt == 8 && nit) {
        for (i = 0; i < nit && d[i] != '\n' && d[i] != '\r'; i += k) {     /* the first line; whole UTF-8 chars */
            k = d[i] < 0x80 ? 1 : d[i] >= 0xf0 ? 4 : d[i] >= 0xe0 ? 3 : d[i] >= 0xc0 ? 2 : 1;
            if (i + k > nit) break;
            if (d[i] < ' ' || d[i] == 127) continue;
            if (!dlg_ins((char *)d + i, k)) break;
        }
    } else if (s->selection != XA_PRIMARY) dlg_paste_req(XA_PRIMARY);
    if (d) XFree(d);
    dlg_draw();
}
static void dlg_key(XKeyEvent *e)
{
    char b[64]; KeySym k = 0; Status st; int n;
    if (dlg.ic) n = Xutf8LookupString(dlg.ic, e, b, sizeof b - 1, &k, &st);
    else n = XLookupString(e, b, sizeof b - 1, &k, 0);
    if (k == XK_Escape) { dlg_close(0); return; }
    if (k == XK_Return || k == XK_KP_Enter) { dlg_close(1); return; }
    if (dlg.kind == D_INFO || dlg.kind == D_DELCARD) return;
    if ((e->state & ControlMask && e->keycode == XKeysymToKeycode(dpy, XK_v)) ||   /* any layout */
        (e->state & ShiftMask && (k == XK_Insert || k == XK_KP_Insert))) {
        dlg_paste_req(XInternAtom(dpy, "CLIPBOARD", False)); return;
    }
    {   int p = dlg_pos(), l = strlen(dlg.text), q;
        if (k == XK_Left || k == XK_KP_Left) dlg.tail = l - u8prev(dlg.text, p);
        else if (k == XK_Right || k == XK_KP_Right) dlg.tail = l - u8next(dlg.text, p);
        else if (k == XK_Home || k == XK_KP_Home) dlg.tail = l;
        else if (k == XK_End || k == XK_KP_End) dlg.tail = 0;
        else if (k == XK_BackSpace) { q = u8prev(dlg.text, p); memmove(dlg.text + q, dlg.text + p, l - p + 1); }
        else if (k == XK_Delete || k == XK_KP_Delete) {
            q = u8next(dlg.text, p); memmove(dlg.text + p, dlg.text + q, l - q + 1); dlg.tail -= q - p;
        } else if (n > 0 && (unsigned char)b[0] >= ' ' && b[0] != 127 && !memchr(b, '\t', n)) dlg_ins(b, n);
    }
    dlg_draw();
}

/* ---------- shortcuts (Keyboard -> Shortcuts…): srclient.conf key.ID=Ctrl+Alt+Shift+V, "" — none,
   no line — the default. A shortcut needs Ctrl, Alt or Super; its keys are not sent to the session ---------- */
#define KM_C 1
#define KM_A 2
#define KM_S 4
#define KM_W 8
#define KM_CAS (KM_C | KM_A | KM_S)
struct hk { const char *id, *en; int act, dm; KeySym dk; int m; KeySym k; };
static struct hk hks[] = {               /* id 0: a section title */
    { 0, N_("Server"), 0, 0, 0, 0, 0 },
    { "reconnect", N_("Reconnect"), A_RECONNECT, 0, 0, 0, 0 },
    { "server", N_("Another server…"), A_SRV_OTHER, 0, 0, 0, 0 },
    { "macnet", N_("A pseudo-MAC of its own for each network (on/off)"), A_MAC_NET, 0, 0, 0, 0 },
    { "mactype", N_("Pass the pseudo-MAC to the session"), A_MAC_TYPE, 0, 0, 0, 0 },
    { "macclip", N_("Pass the pseudo-MAC to the clipboard"), A_MAC_CLIP, 0, 0, 0, 0 },
    { "mic", N_("The microphone of this computer to the session (on/off)"), A_MIC, 0, 0, 0, 0 },
    { "exit", N_("Exit"), A_EXIT, 0, 0, 0, 0 },
    { 0, N_("Keyboard"), 0, 0, 0, 0, 0 },
    { "paste", N_("Pass the clipboard to the session"), A_PASTE, KM_CAS, XK_v, 0, 0 },
    { "get", N_("Get the clipboard of the session…"), A_GET, 0, 0, 0, 0 },
    { "lsync", N_("Synchronize the keyboard layout (on/off)"), A_LSYNC, 0, 0, 0, 0 },
    { "lflip", N_("Fix a layout synchronization failure"), A_LFLIP, KM_CAS, XK_k, 0, 0 },
    { "keys", N_("Shortcuts…"), A_KEYS, 0, 0, 0, 0 },
    { 0, N_("Storage"), 0, 0, 0, 0, 0 },
    { "folder", N_("Pass a folder…"), A_DIR, 0, 0, 0, 0 },
    { "auto", N_("Pass newly plugged drives to the session (on/off)"), A_USB_AUTO, 0, 0, 0, 0 },
    { "sink", N_("Prevent a server failure on a sudden drive removal (on/off)"), A_USB_SINK, 0, 0, 0, 0 },
    { 0, N_("Cards"), 0, 0, 0, 0, 0 },
    { "card", N_("Insert / remove the card"), A_CARD_TGL, KM_CAS, XK_c, 0, 0 },
    { 0, N_("Display"), 0, 0, 0, 0, 0 },
    { "full", N_("Full screen (on/off)"), A_FULL, KM_CAS, XK_f, 0, 0 },
    { "fsres", N_("Full screen: the resolution of the current monitor (on/off)"), A_FS_RES, 0, 0, 0, 0 },
    { "ressess", N_("Window size: as the session"), A_RES_SESS, 0, 0, 0, 0 },
    { "reswin", N_("Window size: fit the current window"), A_RES_WIN, 0, 0, 0, 0 },
    { "menu", N_("The whole menu at the pointer (also in full screen)"), A_MENU, KM_CAS, XK_m, 0, 0 },
    { 0, N_("?"), 0, 0, 0, 0, 0 },
    { "codes", N_("DTU error codes"), A_CODES, 0, 0, 0, 0 },
};
#define NHK (int)(sizeof hks / sizeof hks[0])
static const char *hk_name(int m, KeySym k)     /* Ctrl+Alt+Shift+Super+KEY, "" — none */
{
    static char b[4][80]; static int bi; char *o = b[bi++ & 3]; const char *n;
    o[0] = 0;
    if (!k) return o;
    snprintf(o, 80, "%s%s%s%s", m & KM_C ? "Ctrl+" : "", m & KM_A ? "Alt+" : "", m & KM_S ? "Shift+" : "", m & KM_W ? "Super+" : "");
    if ((n = XKeysymToString(k))) {
        int l = strlen(o);
        snprintf(o + l, 80 - l, "%s", n);
        if (o[l] >= 'a' && o[l] <= 'z') o[l] -= 'a' - 'A';   /* v -> V, space -> Space */
    }
    return o;
}
static int hk_parse(const char *s, int *m, KeySym *k)   /* 0: not a shortcut */
{
    char b[80], *t, *p; int mm = 0;
    snprintf(b, sizeof b, "%s", s);
    for (t = b; (p = strchr(t, '+')) && p[1]; t = p + 1) {
        *p = 0;
        if (!strcasecmp(t, "Ctrl")) mm |= KM_C; else if (!strcasecmp(t, "Alt")) mm |= KM_A;
        else if (!strcasecmp(t, "Shift")) mm |= KM_S; else if (!strcasecmp(t, "Super")) mm |= KM_W;
        else return 0;
    }
    if (!t[0]) return 0;
    if (!t[1] && t[0] >= 'A' && t[0] <= 'Z') t[0] += 'a' - 'A';
    if (!(*k = XStringToKeysym(t))) { t[0] = tolower((unsigned char)t[0]); *k = XStringToKeysym(t); }
    if (!*k || !(mm & (KM_C | KM_A | KM_W))) return 0;
    *m = mm;
    return 1;
}
static void hk_load(void)
{
    int i; char k[40], v[80];
    for (i = 0; i < NHK; i++) {
        if (!hks[i].id) continue;
        hks[i].m = hks[i].dm; hks[i].k = hks[i].dk;
        snprintf(k, sizeof k, "key.%s", hks[i].id);
        if (conf_get(k, v, sizeof v)) {
            if (!v[0]) hks[i].m = hks[i].k = 0;
            else if (!hk_parse(v, &hks[i].m, &hks[i].k)) { hks[i].m = hks[i].dm; hks[i].k = hks[i].dk; }
        }
    }
}
static void hk_save(int i)               /* the default: no line */
{
    char k[40];
    snprintf(k, sizeof k, "key.%s", hks[i].id);
    conf_set(k, hks[i].m == hks[i].dm && hks[i].k == hks[i].dk ? 0 : hk_name(hks[i].m, hks[i].k));
}
static const char *hk_of(int act)        /* the shortcut of a menu item, 0 — none */
{
    int i;
    for (i = 0; i < NHK; i++) if (hks[i].id && hks[i].act == act && hks[i].k) return hk_name(hks[i].m, hks[i].k);
    return 0;
}
static void do_action(int a, int arg);
/* a key in the session's window (srclient.c key): a shortcut is done on the press; its press and
   release are not sent. Kiosk (-K): only those not about the window */
static int hk_key(KeySym k, int down)
{
    int i, m = (shiftmask & 0x11 ? KM_C : 0) | (shiftmask & 0x44 ? KM_A : 0) | (shiftmask & 0x22 ? KM_S : 0) |
               (shiftmask & 0x88 ? KM_W : 0);
    if (!(m & (KM_C | KM_A | KM_W))) return 0;
    if (k >= XK_A && k <= XK_Z) k += XK_a - XK_A;
    for (i = 0; i < NHK; i++)
        if (hks[i].id && hks[i].k == k && hks[i].m == m) {
            int a = hks[i].act;
            if (down && (!kiosk || a == A_PASTE || a == A_LFLIP || a == A_CARD_TGL)) do_action(a, 0);
            return 1;
        }
    return 0;
}

/* the window of shortcuts: a row per item (a click on it, or Enter — press the new shortcut;
   Backspace/Delete — none), "Defaults", "Close" */
static struct { Window w; XftDraw *d; int open, wd, ht, sel, cap, y0, rh, bw, by, bx[2], note_err; char note[300]; } kw;
static void keys_draw(void)
{
    int i, y, bxw = 260, x2;
    XSetForeground(dpy, ugc, px_menu); XFillRectangle(dpy, kw.w, ugc, 0, 0, kw.wd, kw.ht);
    XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, kw.w, ugc, 0, 0, kw.wd - 1, kw.ht - 1);
    text(kw.d, &c_text, 16, 12, _("Shortcuts: click one (or Enter) and press the new keys; Backspace — none."));
    text(kw.d, &c_dim, 16, 12 + fh + 4, _("A shortcut needs Ctrl, Alt or Super; its keys do not reach the session."));
    x2 = kw.wd - 16 - bxw;
    for (i = 0, y = kw.y0; i < NHK; i++, y += kw.rh) {
        if (!hks[i].id) { text_s(kw.d, &c_dim, 16, y + kw.rh - fsh - 1, _(hks[i].en)); continue; }
        if (i == kw.sel || i == kw.cap) { XSetForeground(dpy, ugc, px_hlbg); XFillRectangle(dpy, kw.w, ugc, 8, y, kw.wd - 16, kw.rh); }
        text(kw.d, i == kw.sel || i == kw.cap ? &c_hl : &c_text, 28, y + (kw.rh - fh) / 2, _(hks[i].en));
        XSetForeground(dpy, ugc, i == kw.cap ? px_white : px_bar); XFillRectangle(dpy, kw.w, ugc, x2, y + 1, bxw, kw.rh - 2);
        XSetForeground(dpy, ugc, i == kw.cap ? px_blue : px_line); XDrawRectangle(dpy, kw.w, ugc, x2, y + 1, bxw - 1, kw.rh - 3);
        {   const char *t = i == kw.cap ? _("press the keys…") :
                            hks[i].k ? hk_name(hks[i].m, hks[i].k) : "—";
            text(kw.d, i == kw.cap || hks[i].k ? &c_text : &c_dim, x2 + 8, y + (kw.rh - fh) / 2, t);
        }
    }
    if (kw.note[0]) text(kw.d, kw.note_err ? &c_err : &c_msg, 16, y + 6, kw.note);
    for (i = 0; i < 2; i++) {
        const char *s = i == 0 ? _("Close") : _("Defaults");
        int x = kw.wd - 16 - (i + 1) * kw.bw - i * 8;
        kw.bx[i] = x;
        XSetForeground(dpy, ugc, i == 0 ? px_hlbg : px_bar); XFillRectangle(dpy, kw.w, ugc, x, kw.by, kw.bw, fh + 10);
        XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, kw.w, ugc, x, kw.by, kw.bw - 1, fh + 9);
        text(kw.d, i == 0 ? &c_hl : &c_text, x + (kw.bw - textw(s)) / 2, kw.by + 5, s);
    }
}
static void keys_open(void)
{
    int x, y, rx, ry, i, w = 0, sh = DisplayHeight(dpy, DefaultScreen(dpy)); Window ch;
    if (kw.open || dlg.open) return;
    pop_close(0); tip_hide();
    memset(&kw, 0, sizeof kw); kw.sel = kw.cap = -1;
    for (i = 0; i < NHK; i++) if (textw(_(hks[i].en)) > w) w = textw(_(hks[i].en));
    kw.wd = 28 + w + 24 + 260 + 16;
    i = textw(_("Shortcuts: click one (or Enter) and press the new keys; Backspace — none.")) + 32;
    if (i > kw.wd) kw.wd = i;
    kw.bw = textw(_("Defaults")) + 32; if (kw.bw < 104) kw.bw = 104;
    kw.rh = fh + 8; kw.y0 = 12 + 2 * (fh + 4) + 8;
    while (kw.rh > fh + 2 && kw.y0 + NHK * kw.rh + fh + 12 + fh + 10 + 16 > sh - 40) kw.rh--;   /* a small screen */
    kw.by = kw.y0 + NHK * kw.rh + fh + 16; kw.ht = kw.by + fh + 10 + 14;
    XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), 0, 0, &rx, &ry, &ch);
    x = rx + (tw - kw.wd) / 2; y = ry + (th - kw.ht) / 2;
    if (y + kw.ht > sh) y = sh - kw.ht;
    if (y < 0) y = 0;
    if (x < 0) x = 0;
    kw.w = dlg_window(x, y, kw.wd, kw.ht, _("Shortcuts"));
    kw.d = XftDrawCreate(dpy, kw.w, vis, DefaultColormap(dpy, DefaultScreen(dpy)));
    if (nkeys || shiftmask) { nkeys = 0; shiftmask = 0; if (act) send_kbd(); }
    kw.open = 1;
}
static void keys_close(void)
{
    if (kw.cap >= 0) XUngrabKeyboard(dpy, CurrentTime);
    XftDrawDestroy(kw.d); XDestroyWindow(dpy, kw.w);
    kw.open = 0;
    menus_refresh();
}
static void keys_note(int err, const char *f, ...) __attribute__((format(printf, 2, 3)));
static void keys_note(int err, const char *f, ...)
{
    va_list ap;
    va_start(ap, f); vsnprintf(kw.note, sizeof kw.note, f, ap); va_end(ap);
    kw.note_err = err;
}
static void keys_set(int i, int m, KeySym k)   /* taken from another item: that one has none */
{
    int j;
    kw.note[0] = 0;
    if (k) for (j = 0; j < NHK; j++)
        if (j != i && hks[j].id && hks[j].k == k && hks[j].m == m) {
            hks[j].m = hks[j].k = 0; hk_save(j);
            keys_note(0, _("%s was the shortcut of «%s» — that one has none now"),
                      hk_name(m, k), _(hks[j].en));
        }
    hks[i].m = m; hks[i].k = k; hk_save(i);
}
/* waiting for the keys of item I: the keyboard grabbed meanwhile (else the desktop takes its
   shortcuts, Ctrl+Alt+…, first); keys_uncap — given back */
static void keys_cap(int i)
{
    if (kw.cap < 0) XGrabKeyboard(dpy, kw.w, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    kw.sel = kw.cap = i;
    keys_note(0, "%s", _("Press the new shortcut; Esc — cancel, Backspace — none"));
}
static void keys_uncap(void)
{
    if (kw.cap >= 0) XUngrabKeyboard(dpy, CurrentTime);
    kw.cap = -1;
}
static void keys_step(int d)             /* Up/Down: the next item, not a title */
{
    int i = kw.sel, n;
    for (n = 0; n < NHK; n++) {
        i = i < 0 ? (d > 0 ? 0 : NHK - 1) : (i + d + NHK) % NHK;
        if (hks[i].id) { kw.sel = i; return; }
    }
}
static void keys_key(XKeyEvent *e)
{
    KeySym k = XkbKeycodeToKeysym(dpy, e->keycode, 0, 0);
    int m = (e->state & ControlMask ? KM_C : 0) | (e->state & (Mod1Mask | Mod5Mask) ? KM_A : 0) |
            (e->state & ShiftMask ? KM_S : 0) | (e->state & Mod4Mask ? KM_W : 0);
    if (IsModifierKey(k) || k == XK_ISO_Level3_Shift || k == XK_Super_L || k == XK_Super_R) return;   /* wait for the key */
    if (kw.cap >= 0) {
        int i = kw.cap;
        if (!m && k == XK_Escape) { keys_uncap(); kw.note[0] = 0; }
        else if (!m && (k == XK_BackSpace || k == XK_Delete || k == XK_KP_Delete)) { keys_set(i, 0, 0); keys_uncap(); }
        else if (!(m & (KM_C | KM_A | KM_W)))
            keys_note(1, _("%s: a shortcut needs Ctrl, Alt or Super (the key itself is for the session)"), hk_name(m, k));
        else { keys_set(i, m, k); keys_uncap(); }
        keys_draw(); return;
    }
    if (k == XK_Escape) { keys_close(); return; }
    if (k == XK_Up || k == XK_KP_Up) keys_step(-1);
    else if (k == XK_Down || k == XK_KP_Down) keys_step(1);
    else if ((k == XK_Return || k == XK_KP_Enter || k == XK_space) && kw.sel >= 0) keys_cap(kw.sel);
    else if ((k == XK_Return || k == XK_KP_Enter) && kw.sel < 0) { keys_close(); return; }
    else if ((k == XK_BackSpace || k == XK_Delete || k == XK_KP_Delete) && kw.sel >= 0) keys_set(kw.sel, 0, 0);
    keys_draw();
}
static void keys_click(XButtonEvent *b)
{
    int i;
    if (b->button != Button1) return;
    if (b->y >= kw.by && b->y < kw.by + fh + 10) {
        if (b->x >= kw.bx[0] && b->x < kw.bx[0] + kw.bw) { keys_close(); return; }
        if (b->x >= kw.bx[1] && b->x < kw.bx[1] + kw.bw) {
            for (i = 0; i < NHK; i++) if (hks[i].id) { hks[i].m = hks[i].dm; hks[i].k = hks[i].dk; hk_save(i); }
            keys_uncap(); keys_note(0, "%s", _("All shortcuts are the defaults"));
            keys_draw(); return;
        }
    }
    i = b->y >= kw.y0 ? (b->y - kw.y0) / kw.rh : -1;
    if (i >= 0 && i < NHK && hks[i].id && b->x > 0 && b->x < kw.wd) { keys_cap(i); keys_draw(); }
}

/* ---------- actions ---------- */
static void ui_fullscreen(int on);
static void do_action(int a, int arg)
{
    char l[300], l2[300];
    switch (a) {
    case A_EXIT: leave(2, 0); break;
    case A_CODES: doc_open(0); break;
    case A_ABOUT:
        snprintf(l, sizeof l, _("Built %s %s; the terminal's pseudo-MAC is in the status bar (menu Server: one per network)"), __DATE__, __TIME__);
        dlg_open(D_INFO, 0, _("Sun Ray DTU emulator (srclient, srusb)"),
                 _("A software terminal for Sun Ray Server Software 4.0: screen, keyboard, sound, cards, USB drives, folders"),
                 l);
        break;
    case A_RECONNECT:
        if (!mock) { memset(conns, 0, sizeof conns); cc = act = 0; connect_7009(); }
        ui_msg("%s", _("Reconnected")); break;
    case A_SRV: if (arg < nsv) leave(1, svs[arg].addr); break;
    case A_SRV_OTHER:
        dlg_open(D_SERVER, 0, _("Connect to another Sun Ray server."),
                 _("Address or name (TCP 7009):"), 0);
        break;
    case A_PASTE: paste_req = 1; break;
    case A_GET:                              /* the session sends it itself: srcopy draws it as pixels */
        dlg_open(D_INFO, 0, _("The clipboard of the session comes here by itself, when in the session:"),
                 _("  srcopy — the selection,  srcopy -c — the clipboard,  command | srcopy"),
                 _("Then paste it here as usual (Ctrl+V, the middle button)."));
        break;
    case A_LSYNC: lsync = !lsync; if (lsync) sync_layout(); break;
    case A_LFLIP: sgroup = !sgroup; sync_layout(); break;
    case A_USB:                              /* waiting for the session's quiet: a click keeps it there */
        if (arg < nud) usb_cmd("%s %s", uds[arg].passed && !uds[arg].drain ? "release" : "pass", uds[arg].sys);
        break;
    case A_DIR: dir_dialog(); break;
    case A_FOLDER:
        if (arg >= nfo) break;
        {   struct ud *u = folder_ud(arg);
            if (u && u->passed && !u->drain) usb_cmd("release %s", u->sys);
            else if (folder_ok(arg)) dir_pass(fos[arg].path);
            else ui_msg(_("%s: no such folder"), folder_show(arg));
        }
        break;
    case A_FDEL:
        if (arg >= nfo) break;
        {   struct ud *u = folder_ud(arg);
            if (u && u->passed) usb_cmd("release %s", u->sys);
            ui_msg(_("%s: removed from the list"), folder_show(arg));
            memmove(fos + arg, fos + arg + 1, (nfo - arg - 1) * sizeof *fos); nfo--;
            folders_save(); menus_refresh();
        }
        break;
    case A_USB_AUTO: usb_auto = !usb_auto; usb_cmd("auto %d", usb_auto); break;
    case A_USB_SINK:
        usb_sink = !usb_sink; usb_cmd("sink %d", usb_sink); conf_set("unplug", usb_sink ? "answer" : "gone");
        ui_msg("%s", usb_sink ? _("A drive pulled out while the session writes: srusb answers for it until the server is quiet")
                              : _("A drive pulled out: gone at once, as from a DTU (the server may hang if it was writing)"));
        break;
    case A_CARD: card_insert(arg); break;
    case A_RDR: card_from_reader(arg); break;
    case A_RDR_AUTO: rdr_auto = !rdr_auto; conf_set("reader", rdr_auto ? 0 : "manual"); break;
    case A_RDR_MODE:
        if (rdr_asis == arg) break;
        rdr_asis = arg; conf_set("reader_mode", arg ? "asis" : 0);
        if (card_in && card_rdr >= 0) card_from_reader(card_rdr);   /* again, the other way */
        break;
    case A_RDR_COPY:
        snprintf(l, sizeof l, _("A virtual copy of the card in %s:"), rds[arg].name);
        snprintf(l2, sizeof l2, _("%s.%s — name (for this list):"), rds[arg].type, rds[arg].id);
        dlg_open(D_COPYCARD, arg, l, l2, 0);
        break;
    case A_CARD_OUT: card_out(); break;
    case A_CARD_NEW:
        snprintf(l, sizeof l, _("New smart card %s (a random number)."), CTYPES[arg]);
        dlg_open(D_NEWCARD, arg, l, _("Name (for this list, e.g. the user):"), 0);
        break;
    case A_CARD_DEL:
        if (arg < ncd) {
            snprintf(l, sizeof l, _("Destroy the virtual card %s?"), card_label(arg));
            dlg_open(D_DELCARD, arg, l, _("Its registration on the server stays."), 0);
        }
        break;
    case A_SER_OFF: ser_choose(""); break;
    case A_SER: if (arg < nsp) ser_choose(sps[arg].spec); break;
    case A_SER_HAND: if (arg < nsh) ser_choose(shs[arg].spec); break;
    case A_SER_ADD:
        dlg_open(D_SERIAL, 0, _("A port for the terminal's RS-232 (its port on the server: $UTDEVROOT/dev/term/a)."),
                 _("A path (/dev/pts/3 — e.g. the serial port of a virtual machine), or pty —"),
                 _("a new pseudo-terminal for programs of this computer (pty:LINK — with a link), or tcp:HOST:PORT"));
        snprintf(dlg.text, sizeof dlg.text, "pty");
        break;
    case A_SER_DEL:
        if (arg >= nsh) break;
        ui_msg(_("RS-232: %s removed from the list"), ser_label(shs[arg].spec));
        if (!strcmp(shs[arg].spec, ser_cur)) ser_choose("");
        memmove(shs + arg, shs + arg + 1, (nsh - arg - 1) * sizeof *shs); nsh--;
        ser_hand_save(); menus_refresh();
        break;
    case A_FULL: ui_fullscreen(!fullscr); break;
    case A_MAC_NET:                          /* the SN made anew: the server and srusb get the new one */
        if (!sn_auto || mock) break;
        sn_pernet = !sn_pernet; conf_set("pseudo_mac", sn_pernet ? "network" : 0);
        memset(conns, 0, sizeof conns); cc = act = 0; connect_7009();
        ui_msg(sn_pernet ? _("Pseudo-MAC: one per terminal network — %s")
                         : _("Pseudo-MAC: one for this computer — %s"), mac());
        ui_title(); menus_refresh();
        break;
    case A_MIC:                              /* off: the session gets silence (the recording keeps going) */
        mic_set(!mic_on); conf_set("mic", mic_on ? 0 : "off");
        ui_msg(mic_on ? _("Microphone: the sound of this computer goes to the session when it records")
                      : _("Microphone: off — the session gets silence"));
        menus_refresh(); ui_status_redraw();
        break;
    case A_MAC_TYPE:                         /* typed as the paste: into the focused field of the session */
        if (SN[0]) paste_text((const unsigned char *)SN, strlen(SN));
        break;
    case A_MAC_CLIP:
        if (!SN[0]) break;
        free(clip_text); clip_text = (unsigned char *)strdup(SN); clip_len = strlen(SN);
        XSetSelectionOwner(dpy, XInternAtom(dpy, "CLIPBOARD", False), win, CurrentTime);
        XSetSelectionOwner(dpy, XA_PRIMARY, win, CurrentTime);
        ui_msg(_("Pseudo-MAC %s: in the clipboard"), SN);
        break;
    case A_CARD_TGL: card(!card_in); break;
    case A_MENU: if (!kiosk) ui_menu_key(); break;
    case A_KEYS: keys_open(); break;
    case A_FS_RES:                           /* in full screen already: the monitor's resolution at once */
        fs_res = !fs_res;
        if (fs_res && fullscr && !kiosk) {
            if (!prev_w) { prev_w = W; prev_h = H; }
            set_resolution(DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy)));
        }
        break;
    case A_LANG:
        if (arg >= nlng) break;
        snprintf(lang_set, sizeof lang_set, "%s", arg == -1 ? "" : arg == -2 ? "en" : lngs[arg].code);
        conf_set("lang", lang_set[0] ? lang_set : 0);
        lang_apply();
        ui_title(); menubar_draw(); menus_refresh();
        break;
    case A_RES: if (arg < NRES) res_choose(RES[arg][0], RES[arg][1]); break;
    case A_RES_SCREEN: res_choose(DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy))); break;
    case A_RES_WIN: if (!fullscr) res_choose(tw & ~7, (th - (ui ? MH + SH : 0)) & ~1); break;
    case A_RES_SESS: if (sess_w) res_choose(sess_w, sess_h); break;
    }
    ui_status_redraw();
}

/* ---------- window ---------- */
static void ui_layout(void)
{
    int x, y, ah;
    if (!fullscr && !kiosk) {               /* the window fits the screen of the DTU */
        int nw = W, nh = H + (ui ? MH + SH : 0);
        if (nw != tw || nh != th) { XResizeWindow(dpy, top, nw, nh); tw = nw; th = nh; }
    }
    ah = th - (ui ? MH + SH : 0);
    x = (tw - W) / 2; if (x < 0) x = 0;
    y = (ah - H) / 2; if (y < 0) y = 0;
    XMoveResizeWindow(dpy, win, x, y + (ui ? MH : 0), W, H);
    XClearWindow(dpy, top);
    menubar_draw(); ui_status_redraw();
}
static void ui_fullscreen(int on)
{
    XEvent e;
    if (on == fullscr && !kiosk) return;
    fullscr = on;
    if (!kiosk) ui = !on;
    pop_close(0); tip_hide();
    memset(&e, 0, sizeof e);
    e.xclient.type = ClientMessage; e.xclient.window = top; e.xclient.message_type = a_state;
    e.xclient.format = 32; e.xclient.data.l[0] = on ? 1 : 0; e.xclient.data.l[1] = a_fs; e.xclient.data.l[3] = 1;
    XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    if (on && fs_res && !kiosk) {
        prev_w = W; prev_h = H;
        set_resolution(DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy)));
    } else if (!on && prev_w) { set_resolution(prev_w, prev_h); prev_w = 0; }
    ui_layout();
}
/* the screen of this computer changed its size (RandR: the root window's ConfigureNotify). Xlib keeps
   the size from the connection (DisplayWidth/Height) — updated here, as XRRUpdateConfiguration does
   (without libXrandr). Full screen with the screen's resolution (and the kiosk at the screen's
   size) — the session follows */
static void screen_changed(int w, int h)
{
    Screen *s = DefaultScreenOfDisplay(dpy);
    int ow = s->width, oh = s->height;
    if (w == ow && h == oh) return;
    s->width = w; s->height = h;
    fprintf(stderr, "screen: %dx%d -> %dx%d\n", ow, oh, w, h);
    if (fullscr && !kiosk && fs_res) set_resolution(w, h);
    else if (kiosk && W == ow && H == oh) { tw = w; th = h; set_resolution(w, h); }
    menus_refresh(); ui_layout();
}
static void ui_menu_key(void)               /* Ctrl+Alt+Shift+M: the whole menu at the pointer */
{
    Window r, c; int rx, ry, wx, wy; unsigned m;
    XQueryPointer(dpy, top, &r, &c, &rx, &ry, &wx, &wy, &m);
    pop_open(M_MAIN, 0, rx, ry, 0, 0);
}
static void ui_card_changed(void) { menus_refresh(); ui_status_redraw(); }

static void ui_init(int argc, char **argv)
{
    XSetWindowAttributes wa; const char *lc = getenv("LC_ALL"), *fn = getenv("SR_FONT");
    (void)argc;
    if (!lc || !*lc) lc = getenv("LC_MESSAGES");
    if (!lc || !*lc) lc = getenv("LANG");
    if (lc && strcmp(lc, "C") && strcmp(lc, "POSIX"))   /* ru_RU.UTF-8 -> ru */
        snprintf(lang_env, sizeof lang_env, "%.*s", (int)strcspn(lc, "_.@"), lc);
    lang_scan(argv[0]);
    if (!mock) conf_get("lang", lang_set, sizeof lang_set);
    lang_apply();
    ui = !kiosk;
    uf = XftFontOpenName(dpy, DefaultScreen(dpy), fn ? fn : "Sans-10");
    ufs = XftFontOpenName(dpy, DefaultScreen(dpy), "Sans-8");
    fa = uf->ascent; fh = uf->ascent + uf->descent; fsa = ufs->ascent; fsh = ufs->ascent + ufs->descent;
    MH = fh + 10; SH = fh + 10; IH = fh + 9;
    px_bar = pix(0xeeeeec); px_line = pix(0xb8b8b4); px_hlbg = pix(0x3874d8); px_menu = pix(0xfafaf8);
    px_blue = pix(0x2f6fd0); px_green = pix(0x3a9a40); px_grey = pix(0x8c8c88); px_gold = pix(0xd8b040);
    px_white = pix(0xffffff); px_dark = pix(0x3c4048); px_tip = pix(0xfffff0); px_red = pix(0xc83c32); px_goldd = pix(0xa88420);
    px_orange = pix(0xe8901c);
    xcol(&c_text, 0x202020); xcol(&c_dim, 0x707070); xcol(&c_hl, 0xffffff); xcol(&c_msg, 0x1d5fb0); xcol(&c_white, 0xffffff);
    xcol(&c_err, 0xc83c32);
    a_state = XInternAtom(dpy, "_NET_WM_STATE", False); a_fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    a_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False); a_proto = XInternAtom(dpy, "WM_PROTOCOLS", False);
    tw = W; th = H + (ui ? MH + SH : 0);
    if (kiosk) { tw = DisplayWidth(dpy, DefaultScreen(dpy)); th = DisplayHeight(dpy, DefaultScreen(dpy)); }
    wa.background_pixel = BlackPixel(dpy, DefaultScreen(dpy));
    wa.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | FocusChangeMask | StructureNotifyMask |
                    ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
    top = XCreateWindow(dpy, DefaultRootWindow(dpy), 0, 0, tw, th, 0, depth, InputOutput, vis,
                        CWBackPixel | CWEventMask, &wa);
    XSelectInput(dpy, DefaultRootWindow(dpy), StructureNotifyMask);   /* the screen's size: screen_changed */
    if (kiosk) XChangeProperty(dpy, top, a_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)&a_fs, 1);
    if (getenv("SR_DESKTOP") && atoi(getenv("SR_DESKTOP")) > 0) {   /* the virtual desktop (1..): before mapping */
        long dsk = atoi(getenv("SR_DESKTOP")) - 1;
        XChangeProperty(dpy, top, XInternAtom(dpy, "_NET_WM_DESKTOP", False), XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char *)&dsk, 1);
    }
    XSetWMProtocols(dpy, top, &a_del, 1);
    {   XClassHint ch; ch.res_name = "srclient"; ch.res_class = "SunRay"; XSetClassHint(dpy, top, &ch); }
    wm_icon();
    wa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    win = XCreateWindow(dpy, top, 0, ui ? MH : 0, W, H, 0, depth, InputOutput, vis, CWBackPixel | CWEventMask, &wa);
    gc = XCreateGC(dpy, win, 0, 0); ugc = XCreateGC(dpy, top, 0, 0);
    tdraw = XftDrawCreate(dpy, top, vis, DefaultColormap(dpy, DefaultScreen(dpy)));
    XSetLocaleModifiers("");
    if (!(xim = XOpenIM(dpy, 0, 0, 0))) { XSetLocaleModifiers("@im=none"); xim = XOpenIM(dpy, 0, 0, 0); }
    argv0 = argv[0];                         /* srusb: once the server address is known */
    hk_load();                               /* also kiosk: its shortcuts are the window's */
    {   char v[16];                          /* before the first connection: the SN is made by it */
        sn_pernet = conf_get("pseudo_mac", v, sizeof v) && !strcmp(v, "network");
        mic_on = !(conf_get("mic", v, sizeof v) && !strcmp(v, "off"));
    }
    if (mock) ui_mock();
    else if (!kiosk) {
        char v[16];
        cards_load(); folders_load(); sv_open();
        usb_sink = conf_get("unplug", v, sizeof v) && !strcmp(v, "answer");
        rdr_auto = !(conf_get("reader", v, sizeof v) && !strcmp(v, "manual"));
        rdr_asis = conf_get("reader_mode", v, sizeof v) && !strcmp(v, "asis");
        ser_hand_load();
        {   char sv[300];
            if (conf_get("serial", sv, sizeof sv)) { ser_conf = 1; snprintf(ser_cur, sizeof ser_cur, "%s", strcmp(sv, "off") ? sv : ""); }
        }
    }
    ui_title();
    XMapWindow(dpy, win); XMapWindow(dpy, top); XFlush(dpy);
}

static void bar_click(XButtonEvent *b)
{
    int i;
    if (b->y < MH) {                         /* the menu bar */
        for (i = 0; i < NMB; i++) if (b->x >= mbx[i] - 6 && b->x < mbx[i + 1] - 6) break;
        if (i < NMB) {
            int rx, ry; Window ch;
            XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), mbx[i] - 6, MH, &rx, &ry, &ch);
            mb_cur = i; menubar_draw(); pop_open(mbar[i], 0, rx, ry, 0, 0);
        }
        return;
    }
    if (b->y >= th - SH)                     /* the status bar items */
        for (i = 0; i < nhit; i++) if (b->x >= hits[i].x0 && b->x < hits[i].x1) {
            int k = hits[i].kind, m = k == H_SRV ? M_SRV : k == H_RES ? M_RES : k == H_USB ? M_DRIVES : k == H_SER ? M_RS232 : k == H_MIC ? M_DTU : M_CARDS;
            int rx, ry; Window ch;
            if (k == H_CODE) { doc_open(dtu_shown); return; }
            XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), hits[i].x0, th - SH, &rx, &ry, &ch);
            pop_open(m, 0, rx, ry - 2, 0, 1);
            return;
        }
}
static void bar_hover(int x, int y)
{
    int i, k = -1;
    if (ui && y >= th - SH && y < th)
        for (i = 0; i < nhit; i++) if (x >= hits[i].x0 && x < hits[i].x1) k = hits[i].kind;
    if (k == hover) return;
    hover = k; hover_t = now();
    if (tip && tip_kind != k) tip_hide();
    ui_status_redraw();
}
/* the menu is open: the pointer and keyboard are grabbed (events on top, root coordinates) */
static void pop_event(XEvent *e)
{
    int k, lev;
    if (e->type == MotionNotify) {
        lev = pop_at(e->xmotion.x_root, e->xmotion.y_root, &k);
        if (lev >= 0) pop_select(lev, k);
        else if (mb_cur >= 0 && e->xmotion.y >= 0 && e->xmotion.y < MH && e->xmotion.x >= 0) {
            int i;                           /* along the menu bar: the next menu */
            for (i = 0; i < NMB; i++) if (e->xmotion.x >= mbx[i] - 6 && e->xmotion.x < mbx[i + 1] - 6) break;
            if (i < NMB && i != mb_cur) {
                int rx, ry; Window ch;
                XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), mbx[i] - 6, MH, &rx, &ry, &ch);
                pop_close(1); XftDrawDestroy(pops[0].d); XDestroyWindow(dpy, pops[0].w); npop = 0;
                mb_cur = i; menubar_draw(); pop_open(mbar[i], 0, rx, ry, 0, 0);
            }
        } else if (npop) pop_select(npop - 1, -1);
    } else if (e->type == ButtonPress || e->type == ButtonRelease) {
        lev = pop_at(e->xbutton.x_root, e->xbutton.y_root, &k);
        if (lev < 0) { if (e->type == ButtonPress) pop_close(0); return; }
        if (k < 0) return;
        if (e->type == ButtonRelease || e->xbutton.button > 3) {
            struct mi m = pops[lev].it[k];
            if (m.fl & (F_SEP | F_DIS | F_SUB | F_HDR)) return;
            pop_close(0);
            do_action(m.act, m.arg);
        }
    } else if (e->type == KeyPress) {
        KeySym ks = XLookupKeysym(&e->xkey, 0); struct pop *p = &pops[npop - 1]; int i;
        if (ks == XK_Escape) { pop_close(0); return; }
        if (ks == XK_Left && npop > 1) { pop_close(npop - 1); return; }
        if (ks == XK_Up || ks == XK_Down) {
            for (i = 1; i <= p->n; i++) {
                int j = ((p->sel < 0 ? (ks == XK_Up ? 0 : -1) : p->sel) + (ks == XK_Up ? -i : i) + p->n * 2) % p->n;
                if (!(p->it[j].fl & (F_SEP | F_DIS | F_HDR))) { p->sel = j; break; }
            }
            pop_draw(p); return;
        }
        if ((ks == XK_Right || ks == XK_Return || ks == XK_KP_Enter) && p->sel >= 0) {
            struct mi m = p->it[p->sel];
            if (m.fl & F_SUB) { pop_open(m.arg, 0, p->x + p->wd - 3, p->y + item_y(p, p->sel) - 4, npop, 0);
                                pops[npop - 1].sel = -1; return; }
            if (ks == XK_Right) return;
            pop_close(0); do_action(m.act, m.arg);
        }
    }
}
static int ui_event(XEvent *e)
{
    int i;
    if (dlg.open) {
        if (XFilterEvent(e, None)) return 1;
        if (e->xany.window == dlg.w) {
            if (e->type == MapNotify) dlg_focus(dlg.w);
            else if (e->type == ClientMessage && e->xclient.message_type == a_proto && (Atom)e->xclient.data.l[0] == a_del) dlg_close(0);
            else if (e->type == Expose && !e->xexpose.count) dlg_draw();
            else if (e->type == KeyPress) dlg_key(&e->xkey);
            else if (e->type == SelectionNotify) dlg_paste(&e->xselection);
            else if (e->type == ButtonPress && e->xbutton.button == Button2) dlg_paste_req(XA_PRIMARY);
            else if (e->type == ButtonPress && e->xbutton.button == Button1 && dlg.fy && e->xbutton.y >= dlg.fy &&
                     e->xbutton.y < dlg.fy + fh + 8 && e->xbutton.x >= 16 && e->xbutton.x < dlg.wd - 16) {
                int i = dlg.s0, j; char c[200];           /* the cursor at the click: the nearest boundary */
                while (dlg.text[i]) {
                    j = u8next(dlg.text, i); memcpy(c, dlg.text + dlg.s0, j - dlg.s0); c[j - dlg.s0] = 0;
                    if (21 + textw(c) > e->xbutton.x + (textw(c + (i - dlg.s0)) / 2)) break;
                    i = j;
                }
                dlg.tail = strlen(dlg.text) - i; dlg_draw();
            }
            else if (e->type == ButtonPress) {
                int yb = dlg.ht - 14 - (fh + 10);
                if (e->xbutton.y >= yb && e->xbutton.y < yb + fh + 10) {
                    if (e->xbutton.x >= dlg.bx[0] && e->xbutton.x < dlg.bx[0] + 104) dlg_close(1);
                    else if (dlg.kind != D_INFO && e->xbutton.x >= dlg.bx[1] && e->xbutton.x < dlg.bx[1] + 104) dlg_close(0);
                }
            }
            return 1;
        }
        if (e->type == KeyPress || e->type == KeyRelease || e->type == ButtonPress || e->type == ButtonRelease ||
            e->type == MotionNotify) return 1;
    }
    if (kw.open) {
        if (e->xany.window == kw.w) {
            if (e->type == MapNotify) dlg_focus(kw.w);
            else if (e->type == ClientMessage && e->xclient.message_type == a_proto && (Atom)e->xclient.data.l[0] == a_del) keys_close();
            else if (e->type == Expose && !e->xexpose.count) keys_draw();
            else if (e->type == KeyPress) keys_key(&e->xkey);
            else if (e->type == ButtonPress) keys_click(&e->xbutton);
            return 1;
        }
        if (e->type == KeyPress || e->type == KeyRelease || e->type == ButtonPress || e->type == ButtonRelease ||
            e->type == MotionNotify) return 1;
    }
    if (tip && e->xany.window == tip) { if (e->type == Expose && !e->xexpose.count) tip_draw(); return 1; }
    for (i = 0; i < npop; i++)
        if (e->xany.window == pops[i].w) { if (e->type == Expose && !e->xexpose.count) pop_draw(&pops[i]); return 1; }
    if (npop && (e->type == MotionNotify || e->type == ButtonPress || e->type == ButtonRelease || e->type == KeyPress)) {
        pop_event(e); return 1;
    }
    if (npop && e->type == KeyRelease) return 1;
    if (e->type == MotionNotify && e->xmotion.window == win && hover >= 0) bar_hover(-1, -1);
    if (e->type == ConfigureNotify && e->xconfigure.window == DefaultRootWindow(dpy)) {
        screen_changed(e->xconfigure.width, e->xconfigure.height); return 1;
    }
    if (e->xany.window != top) return 0;
    switch (e->type) {
    case Expose: if (!e->xexpose.count) { menubar_draw(); ui_status_redraw(); } return 1;
    case ConfigureNotify:
        if (e->xconfigure.width != tw || e->xconfigure.height != th) {
            tw = e->xconfigure.width; th = e->xconfigure.height;
            {   int ah = th - (ui ? MH + SH : 0), x = (tw - W) / 2, y = (ah - H) / 2;
                XMoveWindow(dpy, win, x < 0 ? 0 : x, (y < 0 ? 0 : y) + (ui ? MH : 0)); }
            XClearWindow(dpy, top); menubar_draw(); ui_status_redraw();
        }
        return 1;
    case MotionNotify: bar_hover(e->xmotion.x, e->xmotion.y); return 1;
    case LeaveNotify: bar_hover(-1, -1); return 1;
    case ButtonPress: tip_hide(); if (ui) bar_click(&e->xbutton); return 1;
    case ButtonRelease: return 1;
    case ClientMessage:
        if (e->xclient.message_type == a_proto && (Atom)e->xclient.data.l[0] == a_del) leave(2, 0);
        return 1;
    }
    return 0;
}
static void ui_fds(fd_set *rf, int *mx)
{
    if (usb_in >= 0) { FD_SET(usb_in, rf); if (usb_in > *mx) *mx = usb_in; }
    if (msock >= 0) { FD_SET(msock, rf); if (msock > *mx) *mx = msock; }
    if (pick_fd >= 0) { FD_SET(pick_fd, rf); if (pick_fd > *mx) *mx = pick_fd; }
}
static void ui_io(fd_set *rf)
{
    if (usb_in >= 0 && FD_ISSET(usb_in, rf)) usb_read();
    if (msock >= 0 && FD_ISSET(msock, rf)) sv_read();
    if (pick_fd >= 0 && FD_ISSET(pick_fd, rf)) dir_pick_read();
}
/* the session has started / stopped recording (srclient.c mic_req) */
static void ui_mic(int on)
{
    if (on) ui_msg(mic_on ? (mic_fd >= 0 ? _("The session records: the microphone of this computer is on")
                                         : _("The session records: no sound from this computer, silence"))
                          : _("The session records: the microphone is off, silence"));
    else ui_msg("%s", _("The session has stopped recording"));
    if (tip_kind == H_MIC) tip_hide();
    ui_status_redraw();
}
/* the session repainted less than the screen: it started with another resolution (srclient.c) */
static void ui_session_size(void)
{
    if (sess_w) ui_msg(_("The session is %dx%d: it started with another resolution (Window size: as the session)"), sess_w, sess_h);
    menus_refresh(); ui_status_redraw();
}

static void ui_tick(double t)
{
    static double last_sb;
    leave_tick(t);
    if (sn_changed && usb_tried && !sn_busy) {        /* another network: srusb with the new SN */
        sn_changed = 0; usb_stop(); usb_start(argv0); folders_repass(); ui_title(); menus_refresh(); ui_status_redraw();
    }
    if (!usb_tried && !kiosk && !mock && srvname[0] && (SN[0] || sn_busy)) {
        usb_tried = 1; sn_changed = 0;
        if (sn_busy) ui_warn(_("Terminal with pseudo-MAC %s is running already on this computer (another window): not connecting"), mac());
        else { usb_start(argv0); folders_repass(); menus_refresh(); ui_status_redraw(); }
    }
    if (usb_restart_t && t >= usb_restart_t && usb_in < 0) {
        int k;
        usb_restart_t = 0; usb_start(argv0);
        for (k = 0; k < nrepass; k++) if (usb_repass[k][0] == '/') { usb_cmd("dir %s", usb_repass[k]); usb_repass[k][0] = 0; }
        menus_refresh(); ui_status_redraw();
    }
    if (msg[0] && t - msg_t > 10) {
        msg[0] = 0; msg_warn = 0;
        if (msg_next[0]) { snprintf(msg, sizeof msg, "%s", msg_next); msg_next[0] = 0; msg_t = t; }
        ui_status_redraw();
    }
    {   static double bt; int i, a = 0;     /* the drives icon blinks while a drive is active */
        for (i = 0; i < nud; i++) if (uds[i].passed && uds[i].act) a = 1;
        if ((a || blink) && t - bt >= 0.35) { bt = t; blink = a ? !blink : 0; ui_status_redraw(); }
    }
    if (hover >= 0 && !tip && !npop && !dlg.open && t - hover_t > 0.6) tip_show(hover);
    if (tip_kind == -2) { tip_kind = H_SRV; tip_draw(); }
    if (t - last_sb > 1) {                   /* the server LED, the announcement age */
        int i;
        if (mock) for (i = 0; i < nsv; i++) if (t - svs[i].seen > 20) svs[i].seen += 20;
        if (sv_expire(t)) { ui_title(); menus_refresh(); }
        {   /* the code a DTU would show: shown once it holds 3 s (a reconnect is not an error) */
            static int cand; static double cand_t;
            int c = mock ? 0 : tsock < 0 || tconnecting ? dtu_fail : dtu_denied ? 6 : !act ? 26 : 0;
            if (c != cand) { cand = c; cand_t = t; }
            dtu_shown = cand && t - cand_t >= 3 ? cand : 0;
        }
        last_sb = t; ui_status_redraw();
        if (tip && (tip_kind == H_SRV || tip_kind == H_CODE)) tip_draw();
    }
}
