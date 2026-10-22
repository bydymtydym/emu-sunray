/*
 * srui.c — the application window of srclient (included by srclient.c; not with -DNO_UI):
 * a menu bar, a status bar, popup menus and small dialogs, drawn with Xft. Not shown with -K
 * (kiosk: full screen, a terminal of its own) and in full screen (Ctrl+Alt+Shift+M: the menu).
 *   Menus: Terminal (reconnect, exit), Clipboard (paste, layout sync), USB (the drives of this
 *   host: pass to the session / give back, pass new ones automatically), Cards (insert one of the
 *   cards created before, remove, create, delete), View (full screen, resolution).
 *   Status bar: the server and terminal, the resolution, a message; icons of the passed drives
 *   and of the card (a click, left or right, gives their menu).
 *   USB: srusb -c as a child (stdin: commands, stdout: events). Cards: ~/.config/srclient/cards.tsv
 *   (TYPE.ID <tab> NAME). Text follows the locale (ru, else English).
 */
#include <X11/Xft/Xft.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <time.h>

static int ui;                              /* menu and status bar shown (not -K, not full screen) */
static int ru;                              /* Russian text */
#define TR(en, rus) (ru ? (rus) : (en))
static XftFont *uf; static int fa, fh;      /* font: ascent, height */
static int MH, SH, IH;                      /* menu bar, status bar, menu item heights */
static int tw, th;                          /* size of the application window */
static XftDraw *tdraw;
static XftColor c_text, c_dim, c_hl, c_msg;
static GC ugc;
static unsigned long px_bar, px_line, px_hlbg, px_menu, px_blue, px_green, px_grey, px_gold, px_white;
static Atom a_state, a_fs, a_del, a_proto;
static double msg_t; static char msg[400];  /* the status bar message, shown for 10 s */
static int fs_res = 1;                      /* full screen: the resolution of the screen */
static int prev_w, prev_h;                  /* before full screen */

/* ---------- drives of this host (srusb -c) ---------- */
struct ud { char sys[64], kind[8], vp[16], serial[128], name[160]; int passed; unsigned long long size; };
static struct ud uds[32]; static int nud, usb_in = -1, usb_out = -1, usb_auto = 1;
static char usb_buf[4096]; static int usb_n;
static pid_t usb_pid; static const char *argv0; static int usb_tried;

/* ---------- cards ---------- */
struct cd { char tok[160], name[100]; };
static struct cd cds[64]; static int ncd;
static char cards_file[512];

/* ---------- menus ---------- */
enum { M_MAIN, M_TERM, M_CLIP, M_USB, M_CARDS, M_VIEW, M_RES, M_DEL, M_DEV };
enum { A_NONE, A_EXIT, A_RECONNECT, A_PASTE, A_LSYNC, A_LFLIP, A_USB, A_USB_AUTO, A_CARD, A_CARD_OUT,
       A_CARD_NEW, A_CARD_DEL, A_FULL, A_RES, A_RES_SCREEN, A_RES_WIN, A_FS_RES, A_USB_REL };
#define F_SEP 1
#define F_DIS 2
#define F_CHK 4                             /* check box */
#define F_ON  8                             /* checked / selected */
#define F_RAD 16                            /* radio */
#define F_SUB 32                            /* arg: the submenu */
struct mi { char text[220], key[40]; int act, arg, fl; };
struct pop { Window w; XftDraw *d; int menu, arg, n, sel, x, y, wd, ht; struct mi it[48]; };
static struct pop pops[4]; static int npop, mb_cur = -1;
static const int mbar[] = { M_TERM, M_CLIP, M_USB, M_CARDS, M_VIEW };
static int mbx[6];                          /* x of the menu bar titles */
static const int RES[][2] = { {800, 600}, {1024, 768}, {1280, 720}, {1280, 800}, {1280, 1024},
    {1366, 768}, {1440, 900}, {1600, 900}, {1600, 1200}, {1680, 1050}, {1920, 1080}, {1920, 1200} };
#define NRES (int)(sizeof RES / sizeof RES[0])

/* status bar hit areas */
enum { H_USB, H_DEV, H_CARD };
struct hit { int x0, x1, kind, arg; };
static struct hit hits[40]; static int nhit;

/* ---------- dialog ---------- */
enum { D_NEWCARD, D_DELCARD, D_INFO };
static struct { Window w; XftDraw *d; XIC ic; int open, kind, arg, wd, ht, bx[2]; char text[200], line[3][300]; } dlg;
static XIM xim;

static void ui_msg(const char *f, ...) __attribute__((format(printf, 1, 2)));

static unsigned long pix(unsigned rgb)
{
    XColor c; c.red = (rgb >> 16 & 255) * 257; c.green = (rgb >> 8 & 255) * 257; c.blue = (rgb & 255) * 257;
    c.flags = DoRed | DoGreen | DoBlue;
    XAllocColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)), &c);
    return c.pixel;
}
static void xcol(XftColor *c, unsigned rgb)
{
    XRenderColor r; r.red = (rgb >> 16 & 255) * 257; r.green = (rgb >> 8 & 255) * 257;
    r.blue = (rgb & 255) * 257; r.alpha = 0xffff;
    XftColorAllocValue(dpy, vis, DefaultColormap(dpy, DefaultScreen(dpy)), &r, c);
}
static int textw(const char *s)
{
    XGlyphInfo g; XftTextExtentsUtf8(dpy, uf, (const FcChar8 *)s, strlen(s), &g); return g.xOff;
}
static void text(XftDraw *d, XftColor *c, int x, int y, const char *s)   /* y: top of the line */
{
    XftDrawStringUtf8(d, c, uf, x, y + fa, (const FcChar8 *)s, strlen(s));
}
static void fmt_size(unsigned long long b, char *o, int sz)
{
    if (!b) { o[0] = 0; return; }
    if (b >= 1000000000ULL) snprintf(o, sz, "%.1f %s", b / 1e9, TR("GB", "ГБ"));
    else snprintf(o, sz, "%.0f %s", b / 1e6, TR("MB", "МБ"));
    if (ru) { char *p = strchr(o, '.'); if (p) *p = ','; }
}
static const char *card_label(int i)
{
    static char b[300];
    if (cds[i].name[0]) snprintf(b, sizeof b, "%s (%s)", cds[i].name, cds[i].tok);
    else snprintf(b, sizeof b, "%s", cds[i].tok);
    return b;
}
static int card_cur(void)                   /* the inserted card in the list, -1 */
{
    char t[300]; int i;
    if (!card_in) return -1;
    snprintf(t, sizeof t, "%s.%s", CARD, CARDID);
    for (i = 0; i < ncd; i++) if (!strcmp(cds[i].tok, t)) return i;
    return -1;
}

/* ---------- cards file ---------- */
static void cards_save(void)
{
    FILE *f; int i; char d[512];
    snprintf(d, sizeof d, "%s", cards_file); *strrchr(d, '/') = 0;
    mkdir(d, 0755);
    if (!(f = fopen(cards_file, "w"))) { ui_msg("%s: %s", cards_file, strerror(errno)); return; }
    fprintf(f, "# srclient cards: TYPE.ID <tab> NAME (TYPE.ID: the token to register on the server)\n");
    for (i = 0; i < ncd; i++) fprintf(f, "%s\t%s\n", cds[i].tok, cds[i].name);
    fclose(f);
}
static void cards_load(void)
{
    FILE *f; char l[400], t[300];
    const char *h = getenv("HOME");
    snprintf(cards_file, sizeof cards_file, "%s/.config/srclient/cards.tsv", h ? h : ".");
    ncd = 0;
    if ((f = fopen(cards_file, "r"))) {
        while (fgets(l, sizeof l, f) && ncd < 64) {
            char *tab, *e = l + strcspn(l, "\r\n");
            *e = 0;
            if (!l[0] || l[0] == '#' || !strchr(l, '.')) continue;
            tab = strchr(l, '\t');
            if (tab) *tab++ = 0;
            snprintf(cds[ncd].tok, sizeof cds[ncd].tok, "%s", l);
            snprintf(cds[ncd].name, sizeof cds[ncd].name, "%s", tab ? tab : "");
            ncd++;
        }
        fclose(f);
    }
    /* the card of -c/-C: in the list */
    if (*CARD) {
        int i;
        snprintf(t, sizeof t, "%s.%s", CARD, CARDID);
        for (i = 0; i < ncd && strcmp(cds[i].tok, t); i++) ;
        if (i == ncd && ncd < 64) { snprintf(cds[ncd].tok, sizeof cds[ncd].tok, "%s", t); cds[ncd++].name[0] = 0; cards_save(); }
    }
}
static void card_insert(int i)
{
    char *dot;
    if (i < 0 || i >= ncd || i == card_cur()) return;
    if (card_in) card(0);
    snprintf(CARD, sizeof CARD, "%s", cds[i].tok);
    if (!(dot = strchr(CARD, '.'))) return;
    *dot = 0; snprintf(CARDID, sizeof CARDID, "%s", dot + 1);
    card(1);
    ui_msg(TR("Card inserted: %s", "Карта вставлена: %s"), card_label(i));
}
static void card_new(const char *name)
{
    unsigned char r[8]; int fd, i; char tok[100];
    if (ncd >= 64) return;
    if ((fd = open("/dev/urandom", O_RDONLY)) < 0 || read(fd, r, 8) != 8) { if (fd >= 0) close(fd); return; }
    close(fd);
    strcpy(tok, "MicroPayflex.");
    for (i = 0; i < 8; i++) sprintf(tok + 13 + 2 * i, "%02x", r[i]);
    snprintf(cds[ncd].tok, sizeof cds[ncd].tok, "%s", tok);
    snprintf(cds[ncd].name, sizeof cds[ncd].name, "%s", name);
    ncd++; cards_save();
    /* the token to the clipboard: for registering it on the server */
    free(clip_text); clip_text = (unsigned char *)strdup(tok); clip_len = strlen(tok);
    XSetSelectionOwner(dpy, XInternAtom(dpy, "CLIPBOARD", False), win, CurrentTime);
    XSetSelectionOwner(dpy, XA_PRIMARY, win, CurrentTime);
    fprintf(stderr, "card created: %s %s\n", tok, name);
}
static void card_delete(int i)
{
    if (i < 0 || i >= ncd) return;
    if (i == card_cur()) card(0);
    ui_msg(TR("Card deleted: %s", "Карта удалена: %s"), card_label(i));
    memmove(cds + i, cds + i + 1, (ncd - i - 1) * sizeof *cds); ncd--;
    cards_save();
}

/* ---------- srusb ---------- */
static void usb_cmd(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void usb_cmd(const char *f, ...)
{
    char l[300]; va_list ap; int n;
    if (usb_out < 0) return;
    va_start(ap, f); n = vsnprintf(l, sizeof l - 1, f, ap); va_end(ap);
    l[n++] = '\n';
    if (write(usb_out, l, n) < 0) { close(usb_out); usb_out = -1; }
}
static void usb_start(const char *argv0)
{
    char path[600]; int pi[2], po[2]; const char *e = getenv("SR_USB_BIN");
    if (getenv("SR_USB") && !strcmp(getenv("SR_USB"), "0")) return;
    if (e) snprintf(path, sizeof path, "%s", e);
    else {
        snprintf(path, sizeof path, "%s", argv0);
        if (strrchr(path, '/')) strcpy(strrchr(path, '/') + 1, "srusb"); else strcpy(path, "srusb");
    }
    if (strchr(path, '/') && access(path, X_OK)) { fprintf(stderr, "no %s: USB passthrough off\n", path); return; }
    if (pipe(pi) || pipe(po)) return;
    if (!(usb_pid = fork())) {
        dup2(po[0], 0); dup2(pi[1], 1); close(pi[0]); close(po[1]);
        if (ConnectionNumber(dpy) > 2) close(ConnectionNumber(dpy));
        execlp(path, "srusb", "-c", "-n", SN, srvname, (char *)0);
        perror(path); _exit(127);
    }
    close(po[0]); close(pi[1]);
    usb_in = pi[0]; usb_out = po[1];
    fcntl(usb_in, F_SETFL, O_NONBLOCK);
    fcntl(usb_in, F_SETFD, FD_CLOEXEC); fcntl(usb_out, F_SETFD, FD_CLOEXEC);
    usb_cmd("auto %d", usb_auto);
}
static struct ud *ud_find(const char *sys)
{
    int i;
    for (i = 0; i < nud; i++) if (!strcmp(uds[i].sys, sys)) return &uds[i];
    return 0;
}
static void ui_status_redraw(void);
static void menus_refresh(void);
static void usb_line(char *l)
{
    char sys[64], st[16], kind[8], vp[16], ser[128]; unsigned long long sz; int off = 0; struct ud *u;
    fprintf(stderr, "srusb> %s\n", l);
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
        if (u->passed && was != 1) ui_msg(TR("%s: passed to the session", "%s: передан в сеанс"), u->name);
        else if (!u->passed && was == 1) ui_msg(TR("%s: given back to this computer", "%s: возвращён этому компьютеру"), u->name);
        else if (was == -1) ui_msg(TR("%s: on this computer (USB drives menu: pass to the session)", "%s: на этом компьютере (меню «Накопители» — передать в сеанс)"), u->name);
    } else if (sscanf(l, "del %63s", sys) == 1 && (u = ud_find(sys))) {
        ui_msg(TR("%s: unplugged", "%s: вынут"), u->name);
        *u = uds[--nud];
    } else if (!strncmp(l, "msg ", 4)) ui_msg("%s", l + 4);
    menus_refresh(); ui_status_redraw();
}
static int ui_fd(void) { return usb_in; }
static void ui_read(void)
{
    int n = read(usb_in, usb_buf + usb_n, sizeof usb_buf - 1 - usb_n); char *nl;
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
        close(usb_in); usb_in = -1; close(usb_out); usb_out = -1; nud = 0;
        waitpid(usb_pid, 0, WNOHANG);
        ui_msg("%s", TR("USB passthrough stopped (srusb exited, see the log)", "Проброс USB остановлен (srusb завершился, см. журнал)"));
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
static int menu_build(int m, int arg, struct mi *it)
{
    int n = 0, i; char sz[40];
    switch (m) {
    case M_MAIN:
        n = add(it, n, A_NONE, M_TERM, F_SUB, 0, "%s", TR("Terminal", "Терминал"));
        n = add(it, n, A_NONE, M_CLIP, F_SUB, 0, "%s", TR("Clipboard", "Буфер обмена"));
        n = add(it, n, A_NONE, M_USB, F_SUB, 0, "%s", TR("USB drives", "Накопители"));
        n = add(it, n, A_NONE, M_CARDS, F_SUB, 0, "%s", TR("Cards", "Карты"));
        n = add(it, n, A_NONE, M_VIEW, F_SUB, 0, "%s", TR("View", "Вид"));
        break;
    case M_TERM:
        n = add(it, n, A_RECONNECT, 0, 0, 0, "%s", TR("Reconnect", "Переподключиться"));
        n = SEP(n);
        n = add(it, n, A_EXIT, 0, 0, 0, "%s", TR("Exit", "Выход"));
        break;
    case M_CLIP:
        n = add(it, n, A_PASTE, 0, 0, "Ctrl+Alt+Shift+V", "%s", TR("Type the clipboard into the session", "Набрать буфер обмена в сеансе"));
        n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", TR("From the session: the command srcopy there", "Из сеанса: команда srcopy в сеансе"));
        n = SEP(n);
        n = add(it, n, A_LSYNC, 0, F_CHK | (lsync ? F_ON : 0), 0, "%s", TR("Session layout follows this computer", "Раскладка сеанса следует за этим компьютером"));
        n = add(it, n, A_LFLIP, 0, lsync ? 0 : F_DIS, "Ctrl+Alt+Shift+K", "%s", TR("The session layout is the other one (fix)", "Раскладка сеанса — другая (поправить)"));
        break;
    case M_USB:
        if (usb_in < 0) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", TR("USB passthrough is off (srusb)", "Проброс USB выключен (srusb)"));
        else if (!nud) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", TR("No USB drives on this computer", "На этом компьютере нет USB-накопителей"));
        for (i = 0; i < nud; i++) {
            fmt_size(uds[i].size, sz, sizeof sz);
            n = add(it, n, A_USB, i, F_CHK | (uds[i].passed ? F_ON : 0), sz, "%s%s  %s", uds[i].name,
                    !strcmp(uds[i].kind, "cd") ? TR(" (CD/DVD)", " (CD/DVD)") : "", uds[i].vp);
        }
        n = SEP(n);
        n = add(it, n, A_USB_AUTO, 0, F_CHK | (usb_auto ? F_ON : 0) | (usb_in < 0 ? F_DIS : 0), 0, "%s",
                TR("Pass drives plugged in to the session", "Передавать вставленные накопители в сеанс"));
        break;
    case M_DEV:
        n = add(it, n, A_USB_REL, arg, 0, 0, TR("Give back to this computer: %s", "Вернуть этому компьютеру: %s"), uds[arg].name);
        n = SEP(n);
        n = add(it, n, A_NONE, M_USB, F_SUB, 0, "%s", TR("USB drives", "Накопители"));
        break;
    case M_CARDS:
        if (!ncd) n = add(it, n, A_NONE, 0, F_DIS, 0, "%s", TR("No cards (create one)", "Карт нет (создайте)"));
        for (i = 0; i < ncd; i++) n = add(it, n, A_CARD, i, F_RAD | (i == card_cur() ? F_ON : 0), 0, "%s", card_label(i));
        n = add(it, n, A_CARD_OUT, 0, card_in ? 0 : F_DIS, "Ctrl+Alt+Shift+C", "%s", TR("Remove the card", "Вынуть карту"));
        n = SEP(n);
        n = add(it, n, A_CARD_NEW, 0, 0, 0, "%s", TR("Create a card…", "Создать карту…"));
        n = add(it, n, A_NONE, M_DEL, F_SUB | (ncd ? 0 : F_DIS), 0, "%s", TR("Delete a card", "Удалить карту"));
        break;
    case M_DEL:
        for (i = 0; i < ncd; i++) n = add(it, n, A_CARD_DEL, i, 0, 0, "%s…", card_label(i));
        break;
    case M_VIEW:
        n = add(it, n, A_FULL, 0, F_CHK | (fullscr ? F_ON : 0), "Ctrl+Alt+Shift+F", "%s", TR("Full screen", "Полный экран"));
        n = add(it, n, A_FS_RES, 0, F_CHK | (fs_res ? F_ON : 0), 0, "%s", TR("Full screen: the resolution of the screen", "В полном экране — разрешение экрана"));
        n = SEP(n);
        n = add(it, n, A_NONE, M_RES, F_SUB, 0, TR("Resolution: %dx%d", "Разрешение: %dx%d"), W, H);
        break;
    case M_RES:
        for (i = 0; i < NRES; i++)
            n = add(it, n, A_RES, i, F_RAD | (RES[i][0] == W && RES[i][1] == H ? F_ON : 0), 0, "%dx%d", RES[i][0], RES[i][1]);
        n = SEP(n);
        n = add(it, n, A_RES_SCREEN, 0, 0, 0, TR("The screen: %dx%d", "Экран: %dx%d"), DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy)));
        n = add(it, n, A_RES_WIN, 0, fullscr ? F_DIS : 0, 0, "%s", TR("The window size", "Размер окна"));
        break;
    }
    return n;
}

/* ---------- drawing ---------- */
static void icon_flash(Drawable d, int x, int y, unsigned long c)    /* 22 x 12 */
{
    XSetForeground(dpy, ugc, c); XFillRectangle(dpy, d, ugc, x, y + 2, 15, 9);
    XSetForeground(dpy, ugc, px_grey); XFillRectangle(dpy, d, ugc, x + 15, y + 3, 6, 7);
    XSetForeground(dpy, ugc, px_white); XFillRectangle(dpy, d, ugc, x + 17, y + 5, 2, 1);
    XFillRectangle(dpy, d, ugc, x + 17, y + 7, 2, 1);
}
static void icon_cd(Drawable d, int x, int y, unsigned long c)       /* 14 x 14 */
{
    XSetForeground(dpy, ugc, c); XFillArc(dpy, d, ugc, x, y, 14, 14, 0, 360 * 64);
    XSetForeground(dpy, ugc, px_bar); XFillArc(dpy, d, ugc, x + 5, y + 5, 4, 4, 0, 360 * 64);
}
static void icon_card(Drawable d, int x, int y, unsigned long c)     /* 20 x 13 */
{
    XSetForeground(dpy, ugc, c); XFillRectangle(dpy, d, ugc, x, y, 20, 13);
    XSetForeground(dpy, ugc, px_gold); XFillRectangle(dpy, d, ugc, x + 3, y + 4, 6, 5);
}
static void menubar_draw(void)
{
    int i, x = 6;
    if (!ui) return;
    XSetForeground(dpy, ugc, px_bar); XFillRectangle(dpy, top, ugc, 0, 0, tw, MH);
    XSetForeground(dpy, ugc, px_line); XDrawLine(dpy, top, ugc, 0, MH - 1, tw, MH - 1);
    for (i = 0; i < 5; i++) {
        const char *s = i == 0 ? TR("Terminal", "Терминал") : i == 1 ? TR("Clipboard", "Буфер обмена") :
            i == 2 ? TR("USB drives", "Накопители") : i == 3 ? TR("Cards", "Карты") : TR("View", "Вид");
        mbx[i] = x;
        if (mb_cur == i) { XSetForeground(dpy, ugc, px_hlbg); XFillRectangle(dpy, top, ugc, x - 6, 0, textw(s) + 12, MH - 1); }
        text(tdraw, mb_cur == i ? &c_hl : &c_text, x, (MH - fh) / 2, s);
        x += textw(s) + 12;
    }
    mbx[5] = x;
}
static void ui_status_redraw(void)
{
    int y, x, i, w; char l[600];
    if (!ui) return;
    y = th - SH; nhit = 0;
    XSetForeground(dpy, ugc, px_bar); XFillRectangle(dpy, top, ugc, 0, y, tw, SH);
    XSetForeground(dpy, ugc, px_line); XDrawLine(dpy, top, ugc, 0, y, tw, y);
    /* right: the card, then the drives (from the right edge leftwards) */
    x = tw - 8;
    {   int c = card_cur(); const char *s = card_in ? (c >= 0 && cds[c].name[0] ? cds[c].name : CARDID) : TR("no card", "нет карты");
        w = textw(s); x -= w; text(tdraw, card_in ? &c_text : &c_dim, x, y + (SH - fh) / 2, s);
        x -= 24; icon_card(top, x, y + (SH - 13) / 2, card_in ? px_green : px_grey);
        hits[nhit].x0 = x - 2; hits[nhit].x1 = x + 24 + w; hits[nhit].kind = H_CARD; hits[nhit++].arg = 0;
        x -= 14;
    }
    for (i = nud - 1; i >= 0 && nhit < 38; i--) {
        if (!uds[i].passed) continue;
        w = textw(uds[i].name); x -= w; text(tdraw, &c_text, x, y + (SH - fh) / 2, uds[i].name);
        if (!strcmp(uds[i].kind, "cd")) { x -= 18; icon_cd(top, x, y + (SH - 14) / 2, px_blue); }
        else { x -= 26; icon_flash(top, x, y + (SH - 12) / 2, px_blue); }
        hits[nhit].x0 = x - 2; hits[nhit].x1 = x + 26 + w; hits[nhit].kind = H_DEV; hits[nhit++].arg = i;
        x -= 12;
    }
    /* USB: always, grey without passed drives — its menu passes them */
    {   int any = 0;
        for (i = 0; i < nud; i++) any |= uds[i].passed;
        x -= 24; icon_flash(top, x, y + (SH - 12) / 2, usb_in < 0 ? px_line : any ? px_blue : px_grey);
        hits[nhit].x0 = x - 2; hits[nhit].x1 = x + 24; hits[nhit].kind = H_USB; hits[nhit++].arg = 0;
    }
    /* left: where we are connected */
    snprintf(l, sizeof l, TR("Server %s  ·  terminal %s  ·  %dx%d", "Сервер %s  ·  терминал %s  ·  %dx%d"), srvname, SN, W, H);
    text(tdraw, &c_text, 8, y + (SH - fh) / 2, l);
    if (msg[0]) {
        int mx0 = 8 + textw(l) + 24;
        XRectangle r; r.x = mx0; r.y = y; r.width = x - 12 > mx0 ? x - 12 - mx0 : 0; r.height = SH;
        XftDrawSetClipRectangles(tdraw, 0, 0, &r, 1);
        text(tdraw, &c_msg, mx0, y + (SH - fh) / 2, msg);
        XftDrawSetClip(tdraw, 0);
    }
}
static void ui_msg(const char *f, ...)
{
    va_list ap; va_start(ap, f); vsnprintf(msg, sizeof msg, f, ap); va_end(ap);
    msg_t = now(); fprintf(stderr, "status: %s\n", msg);
    ui_status_redraw();
}

static int item_y(struct pop *p, int i)
{
    int y = 4, k;
    for (k = 0; k < i; k++) y += p->it[k].fl & F_SEP ? 9 : IH;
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
        if (i == p->sel && !(m->fl & F_DIS)) {
            XSetForeground(dpy, ugc, px_hlbg); XFillRectangle(dpy, p->w, ugc, 2, y, p->wd - 4, IH); c = &c_hl;
        }
        if (m->fl & (F_CHK | F_RAD)) {
            XSetForeground(dpy, ugc, i == p->sel ? px_white : px_grey);
            if (m->fl & F_RAD) {
                XDrawArc(dpy, p->w, ugc, 8, y + (IH - 11) / 2, 11, 11, 0, 360 * 64);
                if (m->fl & F_ON) XFillArc(dpy, p->w, ugc, 11, y + (IH - 11) / 2 + 3, 6, 6, 0, 360 * 64);
            } else {
                XDrawRectangle(dpy, p->w, ugc, 8, y + (IH - 11) / 2, 10, 10);
                if (m->fl & F_ON) XFillRectangle(dpy, p->w, ugc, 11, y + (IH - 11) / 2 + 3, 5, 5);
            }
        }
        text(p->d, c, 26, y + (IH - fh) / 2, m->text);
        if (m->key[0]) text(p->d, i == p->sel ? &c_hl : &c_dim, p->wd - 12 - textw(m->key), y + (IH - fh) / 2, m->key);
        if (m->fl & F_SUB) {
            XPoint t[3]; int cx = p->wd - 14, cy = y + IH / 2;
            t[0].x = cx; t[0].y = cy - 4; t[1].x = cx + 5; t[1].y = cy; t[2].x = cx; t[2].y = cy + 4;
            XSetForeground(dpy, ugc, i == p->sel ? px_white : px_grey);
            XFillPolygon(dpy, p->w, ugc, t, 3, Convex, CoordModeOrigin);
        }
    }
}

/* ---------- popups ---------- */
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
        if (k > w) w = k;
    }
    p->wd = w; p->ht = item_y(p, p->n) + 4;
}
/* open menu m at root x, y (lev: 0 the first; up: open above y) */
static void pop_open(int m, int arg, int x, int y, int lev, int up)
{
    struct pop *p; XSetWindowAttributes wa; int sw = DisplayWidth(dpy, DefaultScreen(dpy)),
        sh = DisplayHeight(dpy, DefaultScreen(dpy));
    pop_close(lev);
    if (lev >= 4) return;
    if (!lev) {                              /* the session must not see the keys of the menu */
        if (nkeys || shiftmask) { nkeys = 0; shiftmask = 0; if (act) send_kbd(); }
        if (buttons && act) { buttons = 0; send_mouse(); }
    }
    p = &pops[lev]; memset(p, 0, sizeof *p);
    if (m == M_CARDS || m == M_DEL) cards_load();    /* another window may have changed the list */
    p->menu = m; p->arg = arg; p->sel = -1; p->n = menu_build(m, arg, p->it);
    pop_size(p);
    if (up) {                                /* the status bar: above, to the left within the window */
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
static void menus_refresh(void)             /* contents changed (a drive, a card): rebuild */
{
    int i;
    for (i = 0; i < npop; i++) {
        struct pop *p = &pops[i];
        p->n = menu_build(p->menu, p->arg, p->it);
        if (p->sel >= p->n) p->sel = -1;
        pop_size(p); XResizeWindow(dpy, p->w, p->wd, p->ht); pop_draw(p);
    }
}
static int pop_at(int rx, int ry, int *item)
{
    int i, k;
    for (i = npop - 1; i >= 0; i--) {
        struct pop *p = &pops[i];
        if (rx < p->x || rx >= p->x + p->wd || ry < p->y || ry >= p->y + p->ht) continue;
        *item = -1;
        for (k = 0; k < p->n; k++) {
            int y = p->y + item_y(p, k), h = p->it[k].fl & F_SEP ? 9 : IH;
            if (ry >= y && ry < y + h) { *item = k; break; }
        }
        return i;
    }
    return -1;
}
static void pop_select(int lev, int k)
{
    struct pop *p = &pops[lev];
    if (k >= 0 && (p->it[k].fl & (F_SEP | F_DIS))) k = -1;
    if (p->sel == k) return;
    p->sel = k; pop_draw(p);
    if (npop > lev + 1 && (k < 0 || !(p->it[k].fl & F_SUB) || pops[lev + 1].menu != p->it[k].arg)) pop_close(lev + 1);
    if (k >= 0 && (p->it[k].fl & F_SUB) && npop == lev + 1)
        pop_open(p->it[k].arg, 0, p->x + p->wd - 3, p->y + item_y(p, k) - 4, lev + 1, 0);
}

/* ---------- dialogs ---------- */
static void dlg_draw(void)
{
    int i, y = 14, bw = 96;
    XSetForeground(dpy, ugc, px_menu); XFillRectangle(dpy, dlg.w, ugc, 0, 0, dlg.wd, dlg.ht);
    XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, dlg.w, ugc, 0, 0, dlg.wd - 1, dlg.ht - 1);
    for (i = 0; i < 3; i++) if (dlg.line[i][0]) { text(dlg.d, &c_text, 16, y, dlg.line[i]); y += fh + 4; }
    if (dlg.kind == D_NEWCARD) {
        y += 4;
        XSetForeground(dpy, ugc, px_white); XFillRectangle(dpy, dlg.w, ugc, 16, y, dlg.wd - 32, fh + 8);
        XSetForeground(dpy, ugc, px_blue); XDrawRectangle(dpy, dlg.w, ugc, 16, y, dlg.wd - 33, fh + 7);
        text(dlg.d, &c_text, 21, y + 4, dlg.text);
        XSetForeground(dpy, ugc, px_blue);
        XFillRectangle(dpy, dlg.w, ugc, 22 + textw(dlg.text), y + 4, 1, fh);
    }
    /* buttons: OK [Cancel] at the bottom right */
    for (i = 0; i < (dlg.kind == D_INFO ? 1 : 2); i++) {
        const char *s = i == 0 ? (dlg.kind == D_DELCARD ? TR("Delete", "Удалить") : dlg.kind == D_NEWCARD ? TR("Create", "Создать") : "OK")
                               : TR("Cancel", "Отмена");
        int x = dlg.wd - 16 - (i + 1) * bw - i * 8, yb = dlg.ht - 14 - (fh + 10);
        dlg.bx[i] = x;
        XSetForeground(dpy, ugc, i == 0 ? px_hlbg : px_bar); XFillRectangle(dpy, dlg.w, ugc, x, yb, bw, fh + 10);
        XSetForeground(dpy, ugc, px_line); XDrawRectangle(dpy, dlg.w, ugc, x, yb, bw - 1, fh + 9);
        text(dlg.d, i == 0 ? &c_hl : &c_text, x + (bw - textw(s)) / 2, yb + 5, s);
    }
}
static void dlg_open(int kind, int arg, const char *l1, const char *l2, const char *l3)
{
    XSetWindowAttributes wa; int x, y, w = 420, i, rx, ry; Window ch; const char *ls[3];
    if (dlg.open) return;
    pop_close(0);
    memset(&dlg, 0, sizeof dlg);
    dlg.kind = kind; dlg.arg = arg;
    ls[0] = l1; ls[1] = l2; ls[2] = l3;
    for (i = 0; i < 3; i++) if (ls[i]) { snprintf(dlg.line[i], sizeof dlg.line[i], "%s", ls[i]); if (textw(ls[i]) + 32 > w) w = textw(ls[i]) + 32; }
    dlg.wd = w; dlg.ht = 14 + 3 * (fh + 4) + (kind == D_NEWCARD ? fh + 16 : 0) + fh + 10 + 28;
    XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), 0, 0, &rx, &ry, &ch);
    x = rx + (tw - dlg.wd) / 2; y = ry + (th - dlg.ht) / 3;
    wa.override_redirect = True; wa.background_pixel = px_menu;
    wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask;
    dlg.w = XCreateWindow(dpy, DefaultRootWindow(dpy), x, y, dlg.wd, dlg.ht, 0, depth, InputOutput, vis,
                          CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
    dlg.d = XftDrawCreate(dpy, dlg.w, vis, DefaultColormap(dpy, DefaultScreen(dpy)));
    XMapRaised(dpy, dlg.w);
    if (nkeys || shiftmask) { nkeys = 0; shiftmask = 0; if (act) send_kbd(); }
    XGrabKeyboard(dpy, dlg.w, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    XGrabPointer(dpy, dlg.w, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    if (xim) dlg.ic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                                XNClientWindow, dlg.w, XNFocusWindow, dlg.w, (char *)0);
    if (dlg.ic) XSetICFocus(dlg.ic);
    dlg.open = 1;
}
static void dlg_close(int ok)
{
    int kind = dlg.kind, arg = dlg.arg; char t[200];
    snprintf(t, sizeof t, "%s", dlg.text);
    if (dlg.ic) XDestroyIC(dlg.ic);
    XftDrawDestroy(dlg.d); XDestroyWindow(dpy, dlg.w);
    XUngrabKeyboard(dpy, CurrentTime); XUngrabPointer(dpy, CurrentTime);
    dlg.open = 0;
    if (!ok) return;
    if (kind == D_NEWCARD) {
        char l1[300], l3[300];
        card_new(t);
        snprintf(l1, sizeof l1, TR("Card %s created: %s", "Карта %s создана: %s"), t[0] ? t : "", cds[ncd - 1].tok);
        snprintf(l3, sizeof l3, TR("Register on the server: token %s", "Зарегистрировать на сервере: токен %s"), cds[ncd - 1].tok);
        ui_msg(TR("Card created: %s (the token is in the clipboard)", "Карта создана: %s (токен — в буфере обмена)"), cds[ncd - 1].tok);
        dlg_open(D_INFO, 0, l1, TR("The token is in the clipboard. Register it for a user:", "Токен — в буфере обмена. Зарегистрируйте карту за пользователем:"), l3);
    } else if (kind == D_DELCARD) card_delete(arg);
    ui_status_redraw();
}
static void dlg_key(XKeyEvent *e)
{
    char b[64]; KeySym k = 0; Status st; int n;
    if (dlg.ic) n = Xutf8LookupString(dlg.ic, e, b, sizeof b - 1, &k, &st);
    else n = XLookupString(e, b, sizeof b - 1, &k, 0);
    if (k == XK_Escape) { dlg_close(0); return; }
    if (k == XK_Return || k == XK_KP_Enter) { dlg_close(1); return; }
    if (dlg.kind != D_NEWCARD) return;
    if (k == XK_BackSpace) {
        int l = strlen(dlg.text);
        while (l > 0 && (dlg.text[l - 1] & 0xc0) == 0x80) l--;          /* UTF-8 continuation */
        if (l > 0) l--;
        dlg.text[l] = 0;
    } else if (n > 0 && (unsigned char)b[0] >= ' ' && b[0] != 127 && strlen(dlg.text) + n < 60) {
        b[n] = 0;
        if (!strchr(b, '\t')) strcat(dlg.text, b);
    }
    dlg_draw();
}
static void ui_card_new_dialog(void)
{
    dlg_open(D_NEWCARD, 0, TR("New smart card (MicroPayflex, a random number).", "Новая смарт-карта (MicroPayflex, случайный номер)."),
             TR("Name (for this list, e.g. the user):", "Название (для этого списка, например пользователь):"), 0);
}

/* ---------- actions ---------- */
static void ui_fullscreen(int on);
static void do_action(int a, int arg)
{
    char l[300];
    switch (a) {
    case A_EXIT: exit(0);
    case A_RECONNECT: memset(conns, 0, sizeof conns); cc = act = 0; connect_7009(); ui_msg("%s", TR("Reconnected", "Переподключение")); break;
    case A_PASTE: paste_req = 1; break;
    case A_LSYNC: lsync = !lsync; if (lsync) sync_layout(); break;
    case A_LFLIP: sgroup = !sgroup; sync_layout(); break;
    case A_USB: if (arg < nud) usb_cmd("%s %s", uds[arg].passed ? "release" : "pass", uds[arg].sys); break;
    case A_USB_REL: if (arg < nud) usb_cmd("release %s", uds[arg].sys); break;
    case A_USB_AUTO: usb_auto = !usb_auto; usb_cmd("auto %d", usb_auto); break;
    case A_CARD: card_insert(arg); break;
    case A_CARD_OUT: if (card_in) { card(0); ui_msg("%s", TR("Card removed", "Карта вынута")); } break;
    case A_CARD_NEW: ui_card_new_dialog(); break;
    case A_CARD_DEL:
        if (arg < ncd) {
            snprintf(l, sizeof l, TR("Delete the card %s?", "Удалить карту %s?"), card_label(arg));
            dlg_open(D_DELCARD, arg, l, TR("Its registration on the server stays.", "Регистрация на сервере останется."), 0);
        }
        break;
    case A_FULL: ui_fullscreen(!fullscr); break;
    case A_FS_RES: fs_res = !fs_res; break;
    case A_RES: if (arg < NRES) set_resolution(RES[arg][0], RES[arg][1]); break;
    case A_RES_SCREEN: set_resolution(DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy))); break;
    case A_RES_WIN: if (!fullscr) set_resolution(tw & ~7, (th - (ui ? MH + SH : 0)) & ~1); break;
    }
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
    pop_close(0);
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
static void ui_menu_key(void)               /* Ctrl+Alt+Shift+M: the whole menu at the pointer */
{
    Window r, c; int rx, ry, wx, wy; unsigned m;
    XQueryPointer(dpy, top, &r, &c, &rx, &ry, &wx, &wy, &m);
    pop_open(M_MAIN, 0, rx, ry, 0, 0);
}
static void ui_card_changed(void) { menus_refresh(); ui_status_redraw(); }

static void ui_init(int argc, char **argv)
{
    XSetWindowAttributes wa; const char *lc = getenv("LC_ALL");
    (void)argc;
    if (!lc || !*lc) lc = getenv("LC_MESSAGES");
    if (!lc || !*lc) lc = getenv("LANG");
    ru = lc && !strncmp(lc, "ru", 2);
    ui = !kiosk;
    uf = XftFontOpenName(dpy, DefaultScreen(dpy), getenv("SR_FONT") ? getenv("SR_FONT") : "Sans-10");
    fa = uf->ascent; fh = uf->ascent + uf->descent;
    MH = fh + 10; SH = fh + 10; IH = fh + 9;
    px_bar = pix(0xeeeeec); px_line = pix(0xb8b8b4); px_hlbg = pix(0x3874d8); px_menu = pix(0xfafaf8);
    px_blue = pix(0x2f6fd0); px_green = pix(0x3a9a40); px_grey = pix(0x8c8c88); px_gold = pix(0xd8b040);
    px_white = pix(0xffffff);
    xcol(&c_text, 0x202020); xcol(&c_dim, 0x8c8c88); xcol(&c_hl, 0xffffff); xcol(&c_msg, 0x1d5fb0);
    a_state = XInternAtom(dpy, "_NET_WM_STATE", False); a_fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    a_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False); a_proto = XInternAtom(dpy, "WM_PROTOCOLS", False);
    tw = W; th = H + (ui ? MH + SH : 0);
    if (kiosk) { tw = DisplayWidth(dpy, DefaultScreen(dpy)); th = DisplayHeight(dpy, DefaultScreen(dpy)); }
    wa.background_pixel = BlackPixel(dpy, DefaultScreen(dpy));
    wa.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | FocusChangeMask | StructureNotifyMask |
                    ButtonPressMask | ButtonReleaseMask;
    top = XCreateWindow(dpy, DefaultRootWindow(dpy), 0, 0, tw, th, 0, depth, InputOutput, vis,
                        CWBackPixel | CWEventMask, &wa);
    if (kiosk) XChangeProperty(dpy, top, a_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)&a_fs, 1);
    XSetWMProtocols(dpy, top, &a_del, 1);
    {   XClassHint ch; ch.res_name = "srclient"; ch.res_class = "SunRay"; XSetClassHint(dpy, top, &ch); }
    wa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    win = XCreateWindow(dpy, top, 0, ui ? MH : 0, W, H, 0, depth, InputOutput, vis, CWBackPixel | CWEventMask, &wa);
    title();
    gc = XCreateGC(dpy, win, 0, 0); ugc = XCreateGC(dpy, top, 0, 0);
    tdraw = XftDrawCreate(dpy, top, vis, DefaultColormap(dpy, DefaultScreen(dpy)));
    XSetLocaleModifiers("");
    if (!(xim = XOpenIM(dpy, 0, 0, 0))) { XSetLocaleModifiers("@im=none"); xim = XOpenIM(dpy, 0, 0, 0); }
    XMapWindow(dpy, win); XMapWindow(dpy, top); XFlush(dpy);
    if (!kiosk) cards_load();
    argv0 = argv[0];                         /* srusb: once the server address is known */
}

static void bar_click(XButtonEvent *b)
{
    int i;
    if (b->y < MH) {                         /* the menu bar */
        for (i = 0; i < 5; i++) if (b->x >= mbx[i] - 6 && b->x < mbx[i + 1] - 6) break;
        if (i < 5) {
            int rx, ry; Window ch;
            XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), mbx[i] - 6, MH, &rx, &ry, &ch);
            mb_cur = i; menubar_draw(); pop_open(mbar[i], 0, rx, ry, 0, 0);
        }
        return;
    }
    if (b->y >= th - SH)                     /* the status bar icons */
        for (i = 0; i < nhit; i++) if (b->x >= hits[i].x0 && b->x < hits[i].x1) {
            int m = hits[i].kind == H_CARD ? M_CARDS : hits[i].kind == H_DEV ? M_DEV : M_USB;
            pop_open(m, hits[i].arg, b->x_root, b->y_root - 2, 0, 1);
            return;
        }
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
            for (i = 0; i < 5; i++) if (e->xmotion.x >= mbx[i] - 6 && e->xmotion.x < mbx[i + 1] - 6) break;
            if (i < 5 && i != mb_cur) {
                int rx, ry; Window ch;
                XTranslateCoordinates(dpy, top, DefaultRootWindow(dpy), mbx[i] - 6, MH, &rx, &ry, &ch);
                pop_close(1); XftDrawDestroy(pops[0].d); XDestroyWindow(dpy, pops[0].w); npop = 0;
                mb_cur = i; menubar_draw(); pop_open(mbar[i], 0, rx, ry, 0, 0);
            }
        } else if (npop) pop_select(npop - 1, -1);
    } else if (e->type == ButtonPress || e->type == ButtonRelease) {
        lev = pop_at(e->xbutton.x_root, e->xbutton.y_root, &k);
        if (lev < 0) {
            /* outside: a press closes; a release on the menu bar title keeps it (click to open) */
            if (e->type == ButtonPress) {
                int onbar = mb_cur >= 0 && e->xbutton.y >= 0 && e->xbutton.y < MH;
                pop_close(0);
                if (!onbar) return;
            }
            return;
        }
        if (k < 0) return;
        if (e->type == ButtonRelease || e->xbutton.button > 3) {
            struct mi m = pops[lev].it[k];
            if (m.fl & (F_SEP | F_DIS | F_SUB)) return;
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
                if (!(p->it[j].fl & (F_SEP | F_DIS))) { p->sel = j; break; }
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
            if (e->type == Expose && !e->xexpose.count) dlg_draw();
            else if (e->type == KeyPress) dlg_key(&e->xkey);
            else if (e->type == ButtonPress) {
                int yb = dlg.ht - 14 - (fh + 10);
                if (e->xbutton.y >= yb && e->xbutton.y < yb + fh + 10) {
                    if (e->xbutton.x >= dlg.bx[0] && e->xbutton.x < dlg.bx[0] + 96) dlg_close(1);
                    else if (dlg.kind != D_INFO && e->xbutton.x >= dlg.bx[1] && e->xbutton.x < dlg.bx[1] + 96) dlg_close(0);
                }
            }
            return 1;
        }
        if (e->type == KeyPress || e->type == KeyRelease || e->type == ButtonPress || e->type == ButtonRelease ||
            e->type == MotionNotify) return 1;
    }
    for (i = 0; i < npop; i++)
        if (e->xany.window == pops[i].w) { if (e->type == Expose && !e->xexpose.count) pop_draw(&pops[i]); return 1; }
    if (npop && (e->type == MotionNotify || e->type == ButtonPress || e->type == ButtonRelease || e->type == KeyPress)) {
        pop_event(e); return 1;
    }
    if (npop && e->type == KeyRelease) return 1;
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
    case ButtonPress: if (ui) bar_click(&e->xbutton); return 1;
    case ButtonRelease: return 1;
    case ClientMessage:
        if (e->xclient.message_type == a_proto && (Atom)e->xclient.data.l[0] == a_del) exit(0);
        return 1;
    }
    return 0;
}
static void ui_tick(double t)
{
    if (!usb_tried && !kiosk && srvname[0]) { usb_tried = 1; usb_start(argv0); menus_refresh(); ui_status_redraw(); }
    if (msg[0] && t - msg_t > 10) { msg[0] = 0; ui_status_redraw(); }
}
