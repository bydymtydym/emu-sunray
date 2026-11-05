/*
 * srdrv.c — the drives of this host in the window, the same for X11 (srui.c) and Win32 (srwin.c):
 * the list srusb reports (its events: usb_line), the commands to it (usb_cmd), the folders passed as
 * flash drives (folders.tsv), srusb restarted with the drives passed again, leaving with the drives in
 * the session (another server, Exit: given back first). The window gives: usb_write (a line to srusb),
 * usb_running, folders_file, drv_realpath, drv_isdir, home_dir, drv_tip_changed, fmt_size, mkdir_for,
 * ui_msg, ui_warn, menus_refresh, ui_status_redraw, server_switch, msg_*, mock.
 */
static int path_abs(const char *p) { return p[0] == '/' || (p[0] && p[1] == ':' && p[2] == '/'); }   /* Windows: C:/… */
enum { ACT_IDLE, ACT_IO, ACT_SYNC, ACT_REPLUG };
/* ---------- drives of this host (srusb -c) ---------- */
struct ud { char sys[64], kind[8], vp[16], serial[128], name[160], model[160], path[600]; int passed, act, drain; unsigned long long size; };   /* kind dir: a folder (srusb vdisk.c), path */
static struct ud uds[32]; static int nud, usb_auto = 1;
static int usb_sink;                     /* a drive pulled out while the session writes: srusb answers for it
                                            (srclient.conf unplug=answer; default — gone at once, as a DTU) */
static char usb_buf[4096]; static int usb_n;
static int usb_tried;
static double usb_restart_t, usb_restart_w; static int usb_restarts;
static char usb_repass[32][600]; static int nrepass;     /* "/path" — a folder, otherwise sysfs name */
static int leave_kind;                   /* leaving with drives in the session: 1 another server, 2 exit */
static int usb_clean;                    /* srusb said "exit": gives everything back, folders' changes applied */
static void usb_snap(void);

static char ser_cur[300];                /* the chosen one, "" — off (srclient.conf serial=SPEC|off) */
static int ser_conf;                     /* chosen in the window (else SR_SERIAL of srusb, if any) */
static char ser_ptyp[300], ser_ptyl[300];  /* srusb's pseudo-terminal now: the slave, the link */
static int ser_tcp_up;                   /* srusb's TCP line is connected */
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
            if (c || cont || !path_abs(q) || strlen(q) >= sizeof fos[0].path) continue;
            snprintf(fos[nfo].path, sizeof fos[nfo].path, "%s", q); folder_serial(q, fos[nfo].serial, sizeof fos[nfo].serial);
            fos[nfo].on = on; nfo++;
        }
    }
    fclose(f);
}
static int folder_find(const char *p) { int i; for (i = 0; i < nfo; i++) if (!strcmp(fos[i].path, p)) return i; return -1; }
static void folder_add(const char *p)
{
    char rp[600];
    if (!drv_realpath(p, rp, sizeof rp)) snprintf(rp, sizeof rp, "%s", p);
    if (folder_find(rp) >= 0 || nfo >= 32) return;
    snprintf(fos[nfo].path, sizeof fos[nfo].path, "%s", rp); folder_serial(rp, fos[nfo].serial, sizeof fos[nfo].serial);
    fos[nfo].on = 0; nfo++; folders_save();
}
static void folder_on(const char *p, int on)    /* in the session or not: kept for the next start */
{
    int i = folder_find(p);
    if (i >= 0 && fos[i].on != on) { fos[i].on = on; folders_save(); }
}
static int folder_ok(int i) { return drv_isdir(fos[i].path); }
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
    static char b[620]; const char *h = home_dir(); int hl = h ? strlen(h) : 0, n = 0, k, head, tail;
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
    l[n++] = '\n';
    usb_write(l, n);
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
    { "needadmin", N_("%s: passing a drive needs the rights of an administrator — menu Storage, “Drives: with the rights of an administrator”"), 1 },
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
    if (!strcmp(k, "needadmin")) drv_needadmin(a[1]);     /* Windows: SYS — passed once srusb is elevated */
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
        drv_tip_changed();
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
/* srusb's output: n new bytes at usb_buf + usb_n, the lines to usb_line */
static void usb_feed(int n)
{
    char *nl;
    usb_n += n;
    while ((nl = memchr(usb_buf, '\n', usb_n))) {
        *nl = 0; usb_line(usb_buf);
        usb_n -= nl + 1 - usb_buf; memmove(usb_buf, nl + 1, usb_n);
    }
    if (usb_n == (int)sizeof usb_buf - 1) usb_n = 0;
}
/* srusb died: started again in 2 s (at most 5 times a minute), the drives passed then are passed
   again (folders at once, flash drives when srusb lists them) — a folder's changes not yet applied
   are lost with srusb */
static void usb_lost(void)
{
    if (!usb_clean) usb_snap();
    nud = 0; usb_n = 0;
    if (now() - usb_restart_w > 60) { usb_restart_w = now(); usb_restarts = 0; }
    if (usb_restarts++ < 5) {
        usb_restart_t = now() + 2;
        if (usb_clean) ui_msg("%s", _("srusb stopped: restarting"));
        else ui_warn("%s", _("srusb exited: restarting (folders' changes not yet applied are lost)"));
    } else ui_warn("%s", _("USB passthrough stopped (srusb exits again and again, see the log)"));
    usb_clean = 0;
    menus_refresh(); ui_status_redraw();
}
/* leaving (another server, Exit, the window closed) while drives are in the session: they are given
   back first, as with the tick taken off (srusb waits until the session has written all: SRSS aborts
   the drive's I/O once the terminal leaves the server), then it is done; asked again — at once */
static char leave_addr[256]; static double leave_t;
#define LEAVE_MAX 600.0                  /* s: then left anyway */
static int usb_busy(void)
{
    int i, n = 0;
    if (!usb_running()) return 0;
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

