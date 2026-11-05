/*
 * srwin.c — the Win32 window of srclient.c (included in it, as srui.c is for X11): the DTU screen
 * (a DIB section, GDI), native menus, a status bar with the icons (icons/NAME.xpm) and tooltips,
 * keyboard (scan codes -> USB HID, the layout follows the host's input language), mouse, sound
 * (waveOut), the microphone (waveIn), the clipboard both ways, smart cards (virtual — cards.tsv,
 * readers — winscard.dll, srpcsc.c), full screen. Settings and the log — %APPDATA%\srclient
 * (srclient.conf as on Linux: resolution=, pseudo_mac=, mic=, lang=, server=, usb_admin=). USB
 * drives and folders — srusb.exe next to the program (srusbw.c; the list and the commands — srdrv.c,
 * as in the X window); no RS-232. Built with MinGW-w64 (srclient-win.sh).
 */
#include "sri18n.c"                           /* _(), N_(), the catalogs */
#include "icons/server.xpm"
#include "icons/display.xpm"
#include "icons/mic.xpm"
#include "icons/flash.xpm"
#include "icons/card-in.xpm"
#include "icons/card-out.xpm"

static HWND hw, hin;                          /* the window; the input box (another server) */
static HMENU hmenu;
static HDC mdc; static HBITMAP dib, dib_old; static unsigned char *dbits;   /* the DTU screen, 32 bpp */
static HCURSOR scur; static int scur_hide;
static HFONT ufont, sfont; static HWND htip;     /* sfont: the section titles of the menus (smaller) */
static int SH = 26, ox, oy;                   /* the status bar height; the screen in the client area */
static char msg[400]; static int msg_warn; static double msg_t;
static char conf_dir[MAX_PATH];
static int dtu_shown, quit;
static char server_in[256]; static int server_set;
static int in_card = -1;                      /* the input box asks the name of a new card of type CTYPES[in_card] */
static int in_copy = -1;                      /* ... of a virtual copy of the card in reader in_copy */
static const char *CTYPES[] = { "MicroPayflex", "acos3_16k" };   /* as srui.c */
#define NCTYPES (int)(sizeof CTYPES / sizeof CTYPES[0])
enum { H_SRV, H_RES, H_USB, H_CARD, H_MIC, H_CODE, NH };
static RECT hr[NH];                           /* the status bar items (empty: not shown) */
enum { IDM_RECONNECT = 100, IDM_SERVER, IDM_MACNET, IDM_MACTYPE, IDM_MACCLIP, IDM_MIC, IDM_EXIT,
       IDM_PASTE = 200, IDM_LSYNC, IDM_LFLIP, IDM_CARDS = 310, IDM_RDRS = 380, IDM_RDRAUTO = 390, IDM_CNEW = 392, IDM_CDEL = 900, IDM_RCOPY = 760, IDM_RMODE = 770, IDM_CARDOUT = 775,
       IDM_FULL = 400, IDM_RES = 410, IDM_LANG_ENV = 500, IDM_LANG_EN, IDM_LANGS = 510, IDM_ABOUT = 530, IDM_CODES,
       IDM_USB = 600, IDM_FOLDER = 640, IDM_FDEL = 680, IDM_DIR = 720, IDM_USB_AUTO, IDM_USB_SINK, IDM_USB_ADMIN };
enum { MN_SRV, MN_KBD, MN_USB, MN_CARDS, MN_VIEW, MN_HELP, NMN };   /* the menu bar */
#define WM_DIR_PICKED (WM_APP + 1)            /* the folder dialog's thread: lParam — the path (malloc'd UTF-8) */
static const int RES[][2] = { {800, 600}, {1024, 768}, {1280, 720}, {1280, 800}, {1280, 1024},
    {1366, 768}, {1440, 900}, {1600, 900}, {1600, 1200}, {1680, 1050}, {1920, 1080}, {1920, 1200} };
#define NRES (int)(sizeof RES / sizeof RES[0])
struct cd { char tok[200], name[100]; };
static struct cd cds[64]; static int ncd;

static void ui_status_redraw(void);
static void ui_layout(void);
static void ui_msg(const char *f, ...);
static void ui_warn(const char *f, ...);
static int udp_none(void);

/* UTF-8 <-> UTF-16 (the W calls) */
static WCHAR *wz(const char *s)
{
    static WCHAR b[4][2048]; static int k; WCHAR *o = b[k++ & 3];
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, o, 2048)) o[0] = 0;
    return o;
}
static const char *sk_strerror(int e)
{
    static char b[200]; int n;
    n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, 0, e, MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT), b, sizeof b, 0);
    if (n <= 0) snprintf(b, sizeof b, "error %d", e);
    while (n > 0 && (b[n - 1] == '\r' || b[n - 1] == '\n' || b[n - 1] == '.')) b[--n] = 0;
    return b;
}

/* ---------- settings: %APPDATA%\srclient\srclient.conf, KEY=VALUE ---------- */
static void conf_file(char *p, int sz, const char *f) { snprintf(p, sz, "%s\\%s", conf_dir, f); }
static int conf_get(const char *k, char *v, int sz)
{
    char p[MAX_PATH + 40], l[600]; FILE *f; int kl = strlen(k), ok = 0;
    conf_file(p, sizeof p, "srclient.conf");
    if (!(f = fopen(p, "r"))) return 0;
    while (fgets(l, sizeof l, f))
        if (!strncmp(l, k, kl) && l[kl] == '=') { l[strcspn(l, "\r\n")] = 0; snprintf(v, sz, "%s", l + kl + 1); ok = 1; }
    fclose(f);
    return ok;
}
static void conf_set(const char *k, const char *v)   /* v 0: the key removed */
{
    char p[MAX_PATH + 40], t[MAX_PATH + 40], l[600]; FILE *f, *o; int kl = strlen(k);
    conf_file(p, sizeof p, "srclient.conf"); snprintf(t, sizeof t, "%s.new", p);
    if (!(o = fopen(t, "w"))) return;
    if ((f = fopen(p, "r"))) {
        while (fgets(l, sizeof l, f)) if (strncmp(l, k, kl) || l[kl] != '=') fputs(l, o);
        fclose(f);
    }
    if (v) fprintf(o, "%s=%s\n", k, v);
    fclose(o);
    MoveFileExA(t, p, MOVEFILE_REPLACE_EXISTING);
}
static void cards_save(void)
{
    char p[MAX_PATH + 40]; FILE *f; int i;
    conf_file(p, sizeof p, "cards.tsv");
    if (!(f = fopen(p, "w"))) { ui_warn("%s: %s", p, strerror(errno)); return; }
    fprintf(f, "# srclient cards: TYPE.ID <tab> NAME (TYPE.ID: the token to register on the server)\n");
    for (i = 0; i < ncd; i++) fprintf(f, "%s\t%s\n", cds[i].tok, cds[i].name);
    fclose(f);
}
static void cards_load(void)                  /* cards.tsv: TYPE.ID<Tab>NAME, as on Linux */
{
    char p[MAX_PATH + 40], l[400]; FILE *f;
    conf_file(p, sizeof p, "cards.tsv"); ncd = 0;
    if (!(f = fopen(p, "r"))) return;
    while (fgets(l, sizeof l, f) && ncd < 64) {
        char *tab; l[strcspn(l, "\r\n")] = 0;
        if (!l[0] || l[0] == '#' || !strchr(l, '.')) continue;
        if ((tab = strchr(l, '\t'))) *tab++ = 0;
        snprintf(cds[ncd].tok, sizeof cds[0].tok, "%s", l);
        snprintf(cds[ncd].name, sizeof cds[0].name, "%s", tab ? tab : "");
        ncd++;
    }
    fclose(f);
}

/* ---------- drives: srusb.exe connects to 127.0.0.1:PORT (-C), its events and our commands go
   there as lines; the list, the folders, srusb restarted — srdrv.c ---------- */
static SOCKET usb_lsn = INVALID_SOCKET, usb_sk = INVALID_SOCKET;
static HANDLE usb_proc;                       /* srusb.exe: given back and gone once usb_sk is closed */
static char usb_q[8192]; static int usb_qn;   /* the commands before it has connected */
static int usb_admin;                         /* srusb elevated (usb_admin=1): flash drives, CD/DVD */
static volatile LONG usb_elev;                /* the elevated start (ShellExecuteEx waits for UAC: a thread) */
static HANDLE usb_eproc;
static char admin_sys[64];                    /* the drive that needed it: passed once srusb is elevated */
static char msg_next[400]; static int blink;
static void menus_refresh(void) {}            /* the menus are filled when opened */
static void server_switch(const char *name);
static int usb_write(const char *l, int n)
{
    if (usb_sk == INVALID_SOCKET) {
        if (usb_lsn == INVALID_SOCKET || usb_qn + n > (int)sizeof usb_q) return -1;
        memcpy(usb_q + usb_qn, l, n); usb_qn += n; return 0;
    }
    if (send(usb_sk, l, n, 0) != n) return -1;
    return 0;
}
static int usb_running(void) { return usb_sk != INVALID_SOCKET || usb_lsn != INVALID_SOCKET; }
static void folders_file(char *p, int sz) { conf_file(p, sz, "folders.tsv"); }
/* a path as srusb names the folder (srusbw.h realpath_w): full, '/', the drive letter upper case */
static int drv_realpath(const char *p, char *o, int sz)
{
    WCHAR w[MAX_PATH * 2], f[MAX_PATH * 2]; int n; char *c; DWORD a;
    if (!MultiByteToWideChar(CP_UTF8, 0, p, -1, w, MAX_PATH * 2)) return 0;
    for (n = 0; w[n]; n++) if (w[n] == '/') w[n] = '\\';
    if (!GetFullPathNameW(w, MAX_PATH * 2, f, 0)) return 0;
    n = wcslen(f);
    while (n > 3 && f[n - 1] == '\\') f[--n] = 0;
    if ((a = GetFileAttributesW(f)) == INVALID_FILE_ATTRIBUTES) return 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, f, -1, o, sz, 0, 0)) return 0;
    for (c = o; *c; c++) if (*c == '\\') *c = '/';
    if (o[0] && o[1] == ':') o[0] = toupper((unsigned char)o[0]);
    return 1;
}
static int drv_isdir(const char *p)
{
    WCHAR w[MAX_PATH * 2]; DWORD a;
    if (!MultiByteToWideChar(CP_UTF8, 0, p, -1, w, MAX_PATH * 2)) return 0;
    a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static const char *home_dir(void)             /* %USERPROFILE% as srusb writes paths: C:/Users/… */
{
    static char h[MAX_PATH * 3]; WCHAR w[MAX_PATH]; char *c;
    if (!h[0] && GetEnvironmentVariableW(L"USERPROFILE", w, MAX_PATH)) {
        WideCharToMultiByte(CP_UTF8, 0, w, -1, h, sizeof h, 0, 0);
        for (c = h; *c; c++) if (*c == '\\') *c = '/';
        if (h[0] && h[1] == ':') h[0] = toupper((unsigned char)h[0]);
    }
    return h[0] ? h : 0;
}
static void drv_tip_changed(void) { if (htip) SendMessageW(htip, TTM_UPDATE, 0, 0); }
static void drv_needadmin(const char *sys) { snprintf(admin_sys, sizeof admin_sys, "%s", sys); }
static void fmt_size(unsigned long long b, char *o, int sz)
{
    if (!b) { snprintf(o, sz, "%s", _("no medium")); return; }
    if (b >= 1000000000ULL) snprintf(o, sz, "%.1f %s", b / 1e9, _("GB"));
    else snprintf(o, sz, "%.0f %s", b / 1e6, _("MB"));
    if (ru) { char *p = strchr(o, '.'); if (p) *p = ','; }
}
static void mkdir_for(const char *f) { (void)f; }   /* %APPDATA%\srclient: made at start */
#include "srdrv.c"

static DWORD WINAPI usb_elevate(LPVOID a)     /* ShellExecuteEx "runas": UAC asks; the window works on */
{
    WCHAR *x = a, *args = x + wcslen(x) + 1; SHELLEXECUTEINFOW se;
    memset(&se, 0, sizeof se); se.cbSize = sizeof se; se.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    se.lpVerb = L"runas"; se.lpFile = x; se.lpParameters = args; se.nShow = SW_HIDE;
    if (ShellExecuteExW(&se)) { usb_eproc = se.hProcess; InterlockedExchange(&usb_elev, 2); }
    else InterlockedExchange(&usb_elev, 3);   /* refused (or no UAC) */
    free(a);
    return 0;
}
static void usb_stop(void)
{
    if (usb_sk != INVALID_SOCKET) closesocket(usb_sk);   /* srusb gives the drives back and exits */
    if (usb_lsn != INVALID_SOCKET) closesocket(usb_lsn);
    usb_sk = usb_lsn = INVALID_SOCKET; nud = 0; usb_qn = 0; usb_n = 0;
    if (usb_proc) { WaitForSingleObject(usb_proc, 10000); CloseHandle(usb_proc); usb_proc = 0; }
}
static void usb_start(const char *a0)
{
    WCHAR exe[MAX_PATH], *s, args[1200], *buf; char lg[MAX_PATH + 40]; const char *e = getenv("SR_USB"), *pp = getenv("SR_USB_PORT");
    struct sockaddr_in a; int al = sizeof a, verb; u_long nb = 1;
    (void)a0;
    if (e && !strcmp(e, "0")) return;
    GetModuleFileNameW(0, exe, MAX_PATH);
    if ((s = wcsrchr(exe, '\\'))) wcscpy(s + 1, L"srusb.exe");
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) { fprintf(stderr, "no %ls: USB passthrough off\n", exe); return; }
    usb_lsn = socket(AF_INET, SOCK_STREAM, 0);
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (usb_lsn == INVALID_SOCKET || bind(usb_lsn, (struct sockaddr *)&a, sizeof a) || listen(usb_lsn, 1) ||
        getsockname(usb_lsn, (struct sockaddr *)&a, &al)) {
        if (usb_lsn != INVALID_SOCKET) closesocket(usb_lsn);
        usb_lsn = INVALID_SOCKET; return;
    }
    ioctlsocket(usb_lsn, FIONBIO, &nb);
    conf_file(lg, sizeof lg, "srusb.log");
    {   char vb[8]; verb = conf_get("usb_verbose", vb, sizeof vb) && !strcmp(vb, "1"); }   /* srusb -v: its log in detail */
    swprintf(args, 1200, L"%ls-c -C %d -L \"%hs\" -n %hs%ls%hs %hs", verb ? L"-v " : L"", ntohs(a.sin_port), lg, SN, pp ? L" -p " : L"", pp ? pp : "", srvname);
    usb_qn = 0;
    if (usb_admin) {
        int n = wcslen(exe) + 1;
        buf = malloc((n + wcslen(args) + 1) * sizeof *buf); wcscpy(buf, exe); wcscpy(buf + n, args);
        InterlockedExchange(&usb_elev, 1);
        CloseHandle(CreateThread(0, 0, usb_elevate, buf, 0, 0));
    } else {
        STARTUPINFOW si; PROCESS_INFORMATION pi; WCHAR cl[1500];
        memset(&si, 0, sizeof si); si.cb = sizeof si;
        swprintf(cl, 1500, L"\"%ls\" %ls", exe, args);
        if (CreateProcessW(exe, cl, 0, 0, FALSE, CREATE_NO_WINDOW, 0, 0, &si, &pi)) { CloseHandle(pi.hThread); usb_proc = pi.hProcess; }
        else { closesocket(usb_lsn); usb_lsn = INVALID_SOCKET; fprintf(stderr, "srusb.exe: error %lu\n", GetLastError()); return; }
    }
    usb_cmd("auto %d", usb_auto);
    usb_cmd("sink %d", usb_sink);
}
static void usb_accept(void)                  /* srusb has connected: the commands queued meanwhile */
{
    SOCKET k = accept(usb_lsn, 0, 0); u_long nb = 1; int one = 1;
    if (k == INVALID_SOCKET) return;
    closesocket(usb_lsn); usb_lsn = INVALID_SOCKET; usb_sk = k;
    ioctlsocket(usb_sk, FIONBIO, &nb); setsockopt(usb_sk, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
    if (usb_qn) send(usb_sk, usb_q, usb_qn, 0);
    usb_qn = 0;
}
static void usb_read(void)
{
    int n = recv(usb_sk, usb_buf + usb_n, sizeof usb_buf - 1 - usb_n, 0);
    if (n == 0 || (n < 0 && WSAGetLastError() != WSAEWOULDBLOCK)) {
        closesocket(usb_sk); usb_sk = INVALID_SOCKET;
        if (usb_proc) { CloseHandle(usb_proc); usb_proc = 0; }
        usb_lost(); return;
    }
    if (n > 0) usb_feed(n);
}
static void usb_admin_set(int on)             /* srusb again, elevated or not: what is passed — again */
{
    usb_admin = on; conf_set("usb_admin", on ? "1" : 0);
    usb_snap();
    if (on && admin_sys[0] && nrepass < 32) snprintf(usb_repass[nrepass++], 600, "%s", admin_sys);
    admin_sys[0] = 0;
    usb_clean = 1;                            /* not a crash */
    usb_stop(); usb_start(0);
    {   int k; for (k = 0; k < nrepass; k++) if (path_abs(usb_repass[k])) { usb_cmd("dir %s", usb_repass[k]); usb_repass[k][0] = 0; } }
    usb_clean = 0;
    ui_msg("%s", on ? _("Drives: srusb asks Windows for the rights of an administrator") : _("Drives: srusb without the rights of an administrator (folders only)"));
    ui_status_redraw();
}
static DWORD WINAPI dir_thread(LPVOID a)      /* the folder dialog: modal, so a thread of its own */
{
    BROWSEINFOW bi; LPITEMIDLIST il; WCHAR w[MAX_PATH]; char *u;
    (void)a;
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    memset(&bi, 0, sizeof bi); bi.hwndOwner = hw; bi.lpszTitle = wz(_("A folder as a flash drive of the session"));
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    if ((il = SHBrowseForFolderW(&bi))) {
        if (SHGetPathFromIDListW(il, w) && (u = malloc(MAX_PATH * 3))) {
            WideCharToMultiByte(CP_UTF8, 0, w, -1, u, MAX_PATH * 3, 0, 0);
            PostMessageW(hw, WM_DIR_PICKED, 0, (LPARAM)u);
        }
        CoTaskMemFree(il);
    }
    CoUninitialize();
    return 0;
}
static void dir_pass(const char *p)
{
    char rp[600];
    if (!drv_realpath(p, rp, sizeof rp)) { ui_msg(_("%s: no such folder"), p); return; }
    folder_add(rp);
    usb_cmd("dir %s", rp);
}

/* ---------- the screen ---------- */
static void img_alloc(void)
{
    BITMAPINFO bi; HBITMAP n;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    if (!mdc) mdc = CreateCompatibleDC(0);
    n = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, (void **)&dbits, 0, 0);
    if (!n) { fprintf(stderr, "CreateDIBSection %dx%d failed\n", W, H); exit(1); }
    if (dib) { SelectObject(mdc, dib_old); DeleteObject(dib); }
    dib = n; dib_old = SelectObject(mdc, dib);
    memset(dbits, 0, (size_t)W * H * 4);
}
static void flush_screen(void)
{
    int x, y, w, h, i, j; RECT r;
    if (dx1 <= dx0) return;
    x = dx0; y = dy0; w = dx1 - dx0; h = dy1 - dy0; clip(&x, &y, &w, &h);
    dx0 = dx1 = 0;
    if (w <= 0 || h <= 0 || !dbits) return;
    for (j = y; j < y + h; j++) {             /* fbuf B G R -> the DIB B G R x */
        const unsigned char *p = fbuf + (j * W + x) * 3; unsigned char *q = dbits + (j * W + x) * 4;
        for (i = 0; i < w; i++, p += 3, q += 4) { q[0] = p[0]; q[1] = p[1]; q[2] = p[2]; }
    }
    r.left = ox + x; r.top = oy + y; r.right = r.left + w; r.bottom = r.top + h;
    if (hw) InvalidateRect(hw, &r, FALSE);
}
/* the server's cursor (a9): shape and mask, MSB first; colors x B G R — a 32-bit cursor with alpha */
static void cursor(int hx, int hy, int w, int h, const unsigned char *d)
{
    int st = rup(w, 8) / 8, i, j; BITMAPV5HEADER bh; HBITMAP col, msk; unsigned *px; ICONINFO ii; HCURSOR c;
    HDC dc;
    if (w <= 0 || h <= 0) { scur_hide = 1; SetCursor(0); return; }
    memset(&bh, 0, sizeof bh);
    bh.bV5Size = sizeof bh; bh.bV5Width = w; bh.bV5Height = -h; bh.bV5Planes = 1; bh.bV5BitCount = 32;
    bh.bV5Compression = BI_BITFIELDS; bh.bV5RedMask = 0xff0000; bh.bV5GreenMask = 0xff00; bh.bV5BlueMask = 0xff;
    bh.bV5AlphaMask = 0xff000000;
    dc = GetDC(0);
    col = CreateDIBSection(dc, (BITMAPINFO *)&bh, DIB_RGB_COLORS, (void **)&px, 0, 0);
    ReleaseDC(0, dc);
    if (!col) return;
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
        int s = d[8 + j * st + i / 8] >> (7 - i % 8) & 1, m = d[8 + st * h + j * st + i / 8] >> (7 - i % 8) & 1;
        const unsigned char *c = s ? d + 4 : d;           /* foreground: 4..7, background: 0..3 */
        px[j * w + i] = m ? 0xff000000u | c[3] << 16 | c[2] << 8 | c[1] : 0;
    }
    msk = CreateBitmap(w, h, 1, 1, 0);
    memset(&ii, 0, sizeof ii); ii.fIcon = FALSE; ii.xHotspot = hx < w ? hx : 0; ii.yHotspot = hy < h ? hy : 0;
    ii.hbmMask = msk; ii.hbmColor = col;
    c = (HCURSOR)CreateIconIndirect(&ii);
    DeleteObject(col); DeleteObject(msk);
    if (!c) return;
    if (scur) DestroyCursor(scur);
    scur = c; scur_hide = 0;
    {   POINT p; GetCursorPos(&p); ScreenToClient(hw, &p);   /* over the screen: at once */
        if (p.x >= ox && p.y >= oy && p.x < ox + W && p.y < oy + H && GetForegroundWindow() == hw) SetCursor(scur); }
}
static void title(void)
{
    char t[300];
    snprintf(t, sizeof t, _("Sun Ray DTU emulator — %s"), srvname);
    if (hw) SetWindowTextW(hw, wz(t));
}

/* ---------- the clipboard ---------- */
static void clip_set(const char *s, int n)    /* UTF-8 -> CF_UNICODETEXT */
{
    int wl = MultiByteToWideChar(CP_UTF8, 0, s, n, 0, 0); HGLOBAL g; WCHAR *w;
    if (!OpenClipboard(hw)) return;
    EmptyClipboard();
    if ((g = GlobalAlloc(GMEM_MOVEABLE, (wl + 1) * sizeof(WCHAR))) && (w = GlobalLock(g))) {
        MultiByteToWideChar(CP_UTF8, 0, s, n, w, wl); w[wl] = 0; GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}
static void clip_own(void)                    /* srcopy's text -> the clipboard */
{
    clip_set((const char *)clip_text, (int)clip_len);
    ui_msg(_("Copied from the session: %lu bytes"), clip_len);
}
static void paste_begin(void)                 /* the keys released: type the clipboard */
{
    HANDLE g; WCHAR *w; char *u; int n;
    paste_req = 0;
    if (!OpenClipboard(hw)) return;
    if ((g = GetClipboardData(CF_UNICODETEXT)) && (w = GlobalLock(g))) {
        n = WideCharToMultiByte(CP_UTF8, 0, w, -1, 0, 0, 0, 0);
        if (n > 1 && (u = malloc(n))) {
            WideCharToMultiByte(CP_UTF8, 0, w, -1, u, n, 0, 0);
            paste_text((const unsigned char *)u, n - 1); free(u);
        }
        GlobalUnlock(g);
    } else ui_msg("%s", _("The clipboard is empty"));
    CloseClipboard();
}

/* ---------- sound: waveOut 48 kHz stereo; the microphone: waveIn 48 kHz mono ---------- */
static HWAVEOUT wo; static WAVEHDR *woh[64]; static int nwoh;
static void win_audio_reap(void)
{
    int i;
    for (i = 0; i < nwoh; )
        if (woh[i]->dwFlags & WHDR_DONE) {
            waveOutUnprepareHeader(wo, woh[i], sizeof *woh[i]); free(woh[i]);
            woh[i] = woh[--nwoh];
        } else i++;
}
static void win_audio_open(void)
{
    WAVEFORMATEX f;
    memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = 48000; f.wBitsPerSample = 16;
    f.nBlockAlign = 4; f.nAvgBytesPerSec = 48000 * 4;
    if (waveOutOpen(&wo, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        fprintf(stderr, "waveOutOpen failed: no sound\n"); wo = 0; return;
    }
    afd = 1;                                  /* audio() takes the b1 blocks */
}
static void win_audio_write(const short *lr, int frames)
{
    WAVEHDR *h;
    if (!wo || frames <= 0) return;
    win_audio_reap();
    if (nwoh >= 48) return;                   /* more than ~0.5 s queued: late, dropped */
    if (!(h = malloc(sizeof *h + frames * 4))) return;
    memset(h, 0, sizeof *h); h->lpData = (char *)(h + 1); h->dwBufferLength = frames * 4;
    memcpy(h->lpData, lr, frames * 4);
    if (waveOutPrepareHeader(wo, h, sizeof *h) || waveOutWrite(wo, h, sizeof *h)) { free(h); return; }
    woh[nwoh++] = h;
}
#define NWIH 8
static HWAVEIN wi; static WAVEHDR wih[NWIH]; static short wib[NWIH][480];
static unsigned char wacc[960]; static int nwacc;
static int win_mic_open(void)
{
    WAVEFORMATEX f; int i;
    memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 1; f.nSamplesPerSec = 48000; f.wBitsPerSample = 16;
    f.nBlockAlign = 2; f.nAvgBytesPerSec = 48000 * 2;
    if (waveInOpen(&wi, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { wi = 0; return 0; }
    for (i = 0; i < NWIH; i++) {             /* 10 ms each */
        memset(&wih[i], 0, sizeof wih[i]); wih[i].lpData = (char *)wib[i]; wih[i].dwBufferLength = sizeof wib[i];
        waveInPrepareHeader(wi, &wih[i], sizeof wih[i]); waveInAddBuffer(wi, &wih[i], sizeof wih[i]);
    }
    nwacc = 0; waveInStart(wi);
    return 1;
}
static void win_mic_close(void)
{
    int i;
    if (!wi) return;
    waveInReset(wi);
    for (i = 0; i < NWIH; i++) waveInUnprepareHeader(wi, &wih[i], sizeof wih[i]);
    waveInClose(wi); wi = 0;
}
static void win_mic_poll(void)               /* the recorded buffers -> packets of 240 samples */
{
    int i, k, n;
    if (!wi || mic_fd < 0) return;
    for (k = 0; k < NWIH; k++) {
        if (!(wih[k].dwFlags & WHDR_DONE)) continue;
        n = wih[k].dwBytesRecorded;
        for (i = 0; i < n; ) {
            int c = 480 - nwacc < n - i ? 480 - nwacc : n - i;
            memcpy(wacc + nwacc, (char *)wib[k] + i, c); nwacc += c; i += c;
            if (nwacc == 480) { mic_send(wacc); nwacc = 0; }
        }
        wih[k].dwFlags &= ~WHDR_DONE; wih[k].dwBytesRecorded = 0;
        waveInAddBuffer(wi, &wih[k], sizeof wih[k]);
    }
}

/* ---------- the terminal's name ---------- */
static int win_sn_lock(void)                  /* one window per SN on this computer: a named mutex */
{
    static HANDLE m; char n[80];
    if (m) { CloseHandle(m); m = 0; }
    snprintf(n, sizeof n, "Local\\srclient-%s", SN);
    m = CreateMutexA(0, FALSE, n);
    if (m && GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(m); m = 0; return -1; }
    return 0;
}
/* " NETWORK/PREFIX" of this computer's address towards the server (pseudo_mac=network) */
static void win_netkey(char *key, int sz, const struct sockaddr_in *to)
{
    struct sockaddr_in l; int ll = sizeof l, s; ULONG bl = 15000; IP_ADAPTER_ADDRESSES *aa, *a;
    IP_ADAPTER_UNICAST_ADDRESS *u;
    if ((s = socket(AF_INET, SOCK_DGRAM, 0)) < 0) return;
    if (connect(s, (const struct sockaddr *)to, sizeof *to) < 0 || getsockname(s, (struct sockaddr *)&l, &ll) < 0) { closesocket(s); return; }
    closesocket(s);
    if (!(aa = malloc(bl))) return;
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, 0, aa, &bl) == NO_ERROR)
        for (a = aa; a; a = a->Next) for (u = a->FirstUnicastAddress; u; u = u->Next) {
            struct sockaddr_in *ua = (struct sockaddr_in *)u->Address.lpSockaddr; unsigned long m, net; int pre = u->OnLinkPrefixLength;
            if (ua->sin_family != AF_INET || ua->sin_addr.s_addr != l.sin_addr.s_addr) continue;
            m = pre ? 0xffffffffUL << (32 - pre) & 0xffffffffUL : 0; net = ntohl(l.sin_addr.s_addr) & m;
            snprintf(key + strlen(key), sz - strlen(key), " %lu.%lu.%lu.%lu/%d",
                     net >> 24 & 255, net >> 16 & 255, net >> 8 & 255, net & 255, pre);
            free(aa); return;
        }
    free(aa);
}

/* ---------- keyboard: scan codes (set 1) -> USB HID, as the X window takes the key, not the layout ---------- */
static const unsigned char SC_HID[0x59] = {
    0, 0x29, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2d, 0x2e, 0x2a, 0x2b,
    0x14, 0x1a, 0x08, 0x15, 0x17, 0x1c, 0x18, 0x0c, 0x12, 0x13, 0x2f, 0x30, 0x28, 0, 0x04, 0x16,
    0x07, 0x09, 0x0a, 0x0b, 0x0d, 0x0e, 0x0f, 0x33, 0x34, 0x35, 0, 0x31, 0x1d, 0x1b, 0x06, 0x19,
    0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0, 0x55, 0, 0x2c, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e,
    0x3f, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5f, 0x60, 0x61, 0x56, 0x5c, 0x5d, 0x5e, 0x57, 0x59,
    0x5a, 0x5b, 0x62, 0x63, 0, 0, 0x64, 0x44, 0x45 };
static int sc_mod(int sc, int ext)            /* c1 modifier bits, as modbit (srclient.c) */
{
    switch (sc) {
    case 0x1d: return 0x01;                   /* Ctrl (both) */
    case 0x2a: return 0x02;
    case 0x36: return 0x20;
    case 0x38: return ext ? 0x40 : 0x04;      /* right Alt: AltGr */
    case 0x5b: return ext ? 0x08 : 0;
    case 0x5c: return ext ? 0x80 : 0;
    }
    return 0;
}
static int sc_hid(int sc, int ext, int vk)
{
    if (vk == VK_PAUSE) return 0x48;
    if (vk == VK_NUMLOCK) return 0x53;
    if (ext) switch (sc) {
        case 0x1c: return 0x58; case 0x35: return 0x54; case 0x37: return 0x46; case 0x47: return 0x4a;
        case 0x48: return 0x52; case 0x49: return 0x4b; case 0x4b: return 0x50; case 0x4d: return 0x4f;
        case 0x4f: return 0x4d; case 0x50: return 0x51; case 0x51: return 0x4e; case 0x52: return 0x49;
        case 0x53: return 0x4c; case 0x5d: return 0x65;
        default: return 0;
    }
    return sc < (int)sizeof SC_HID ? SC_HID[sc] : 0;
}
static void card_toggle(void);
static void ui_menu_key(void);
static void win_key(int sc, int ext, int vk, int down, int rep)
{
    int m = sc_mod(sc, ext), c = sc_hid(sc, ext, vk), i;
    if (getenv("SR_DEBUG")) fprintf(stderr, "key sc %02x%s vk %02x %s%s mods %02x\n", sc, ext ? "e" : "", vk, down ? "down" : "up", rep ? " (repeat)" : "", shiftmask);
    if (rep && down) return;                  /* the terminal repeats the state itself (tick) */
    if (pqi < pqn) {                          /* pasting: a key (Esc) stops it and is not sent */
        if (down && !m) paste_cancel(PC_KEY);
        return;
    }
    if (m) {
        /* the session's switch: Shift_L pressed while only Alt is held (GKB) */
        if (down && m == 0x02 && (shiftmask & 0xff) == 0x04) { sgroup = !sgroup; lay_t = now(); }
        if (down) shiftmask |= m; else shiftmask &= ~m;
        send_kbd(); return;
    }
    if ((shiftmask & 0x01) && (shiftmask & 0x44) && (shiftmask & 0x22)) {   /* Ctrl+Alt+Shift+… */
        switch (c) {
        case 0x0e: if (down) { sgroup = !sgroup; sync_layout(); } return;       /* K: fix the layout */
        case 0x19: if (down) paste_req = 1; return;                              /* V: paste */
        case 0x06: if (down) card_toggle(); return;                              /* C: card */
        case 0x09: if (down && !kiosk) ui_fullscreen(!fullscr); return;          /* F: full screen */
        case 0x10: if (down && !kiosk) ui_menu_key(); return;                    /* M: the menu */
        }
    }
    if (!c) return;
    for (i = 0; i < nkeys && keys[i] != c; i++) ;
    if (down && i == nkeys && nkeys < 6) keys[nkeys++] = c;
    if (!down && i < nkeys) { memmove(keys + i, keys + i + 1, nkeys - i - 1); nkeys--; }
    send_kbd();
}
static void win_layout_changed(HKL k)         /* the host's input language: us = English, ru = other */
{
    hgroup = PRIMARYLANGID(LOWORD((ULONG_PTR)k)) != LANG_ENGLISH;
    if (getenv("SR_DEBUG")) fprintf(stderr, "input language %04x, group %d, session %d\n", LOWORD((ULONG_PTR)k), hgroup, sgroup);
    sync_layout();
}
/* the debug channel's key names: the X keysym names srctl uses */
static int win_key_name(const char *n, int *mods)
{
    static const struct { const char *n; int h; } T[] = {
        {"Return", 0x28}, {"Escape", 0x29}, {"BackSpace", 0x2a}, {"Tab", 0x2b}, {"space", 0x2c},
        {"minus", 0x2d}, {"equal", 0x2e}, {"bracketleft", 0x2f}, {"bracketright", 0x30}, {"backslash", 0x31},
        {"semicolon", 0x33}, {"apostrophe", 0x34}, {"grave", 0x35}, {"comma", 0x36}, {"period", 0x37},
        {"slash", 0x38}, {"Caps_Lock", 0x39}, {"Print", 0x46}, {"Scroll_Lock", 0x47}, {"Pause", 0x48},
        {"Insert", 0x49}, {"Home", 0x4a}, {"Prior", 0x4b}, {"Page_Up", 0x4b}, {"Delete", 0x4c}, {"End", 0x4d},
        {"Next", 0x4e}, {"Page_Down", 0x4e}, {"Right", 0x4f}, {"Left", 0x50}, {"Down", 0x51}, {"Up", 0x52},
        {"Num_Lock", 0x53}, {"Menu", 0x65} };
    unsigned i;
    if (!n[1] && n[0] >= 'a' && n[0] <= 'z') return 4 + n[0] - 'a';
    if (!n[1] && n[0] >= 'A' && n[0] <= 'Z') { *mods |= 0x02; return 4 + n[0] - 'A'; }
    if (!n[1] && n[0] >= '1' && n[0] <= '9') return 0x1e + n[0] - '1';
    if (!strcmp(n, "0")) return 0x27;
    if ((n[0] == 'F' || n[0] == 'f') && atoi(n + 1) >= 1 && atoi(n + 1) <= 12) return 0x3a + atoi(n + 1) - 1;
    for (i = 0; i < sizeof T / sizeof T[0]; i++) if (!strcmp(n, T[i].n)) return T[i].h;
    return 0;
}

/* ---------- the status bar: icons at the left, then a separator and the text ---------- */
struct xi { char **x; int w, h, nc, ok; unsigned rgb[16]; char none[16], sym[16]; unsigned char *ix; };
static struct xi xi_srv = { xpm_server }, xi_disp = { xpm_display }, xi_mic = { xpm_mic }, xi_flash = { xpm_flash },
                 xi_cin = { xpm_card_in }, xi_cout = { xpm_card_out };
static int xi_parse(struct xi *c)             /* XPM, 1 character a pixel (icons/NAME.xpm) */
{
    int cpp, i, x, y, k;
    if (c->ok) return c->ok > 0;
    c->ok = -1;
    if (sscanf(c->x[0], "%d %d %d %d", &c->w, &c->h, &c->nc, &cpp) != 4 || c->nc > 16 || cpp != 1) return 0;
    for (i = 0; i < c->nc; i++) {
        char *l = c->x[1 + i] + 1, t[16], v[32]; int n;
        c->rgb[i] = 0; c->none[i] = c->sym[i] = 0;
        while (sscanf(l, " %15s %31s%n", t, v, &n) == 2) {
            if (!strcmp(t, "c")) { if (!strcasecmp(v, "None")) c->none[i] = 1; else if (v[0] == '#') c->rgb[i] = strtoul(v + 1, 0, 16); }
            else if (!strcmp(t, "s")) c->sym[i] = 1;
            l += n;
        }
    }
    c->ix = malloc(c->w * c->h);
    for (y = 0; y < c->h; y++) for (x = 0; x < c->w; x++) {
        char q = c->x[1 + c->nc + y][x];
        for (k = 0; k < c->nc && c->x[1 + k][0] != q; k++) ;
        c->ix[y * c->w + x] = k < c->nc ? k : 0;
    }
    c->ok = 1;
    return 1;
}
static COLORREF rgbc(unsigned v) { return RGB(v >> 16 & 255, v >> 8 & 255, v & 255); }
static void xi_draw(HDC dc, struct xi *c, int x, int y, unsigned sym)
{
    int i;
    if (!xi_parse(c)) return;
    for (i = 0; i < c->w * c->h; i++) {
        int k = c->ix[i];
        if (!c->none[k]) SetPixelV(dc, x + i % c->w, y + i / c->w, rgbc(c->sym[k] ? sym : c->rgb[k]));
    }
}
#define C_BAR 0xedeceb
#define C_LINE 0xbdbab5
#define C_TEXT 0x2e3436
#define C_MSG 0x204a87
#define C_ERR 0xcc0000
#define C_GREEN 0x3a9a40
#define C_ORANGE 0xe08a10
#define C_RED 0xd03030
#define C_BLUE 0x3c78c8
#define C_GREY 0x9a9a9a
static void status_layout(void)
{
    RECT c; int y, x, i;
    GetClientRect(hw, &c);
    for (i = 0; i < NH; i++) SetRectEmpty(&hr[i]);
    if (fullscr) return;
    y = c.bottom - SH; x = 2;
    SetRect(&hr[H_SRV], x, y, x + 24, c.bottom); x += 26;
    SetRect(&hr[H_RES], x, y, x + 30, c.bottom); x += 32;
    {   int i2, any = 0; for (i2 = 0; i2 < nud; i2++) any += uds[i2].passed;
        SetRect(&hr[H_USB], x, y, x + 34 + (any ? 12 : 0), c.bottom); x += 36 + (any ? 12 : 0); }
    SetRect(&hr[H_CARD], x, y, x + 32, c.bottom); x += 34;
    if (mic_live) { SetRect(&hr[H_MIC], x, y, x + 22, c.bottom); x += 24; }
    if (dtu_shown) SetRect(&hr[H_CODE], x + 8, y, x + 8 + 110, c.bottom);
    if (htip) {                               /* only the rects that changed: TTM_NEWTOOLRECT hides a shown tip */
        static RECT old[NH]; TOOLINFOW ti;
        for (i = 0; i < NH; i++) {
            if (EqualRect(&old[i], &hr[i])) continue;
            old[i] = hr[i];
            memset(&ti, 0, sizeof ti); ti.cbSize = TTTOOLINFOW_V2_SIZE;   /* comctl32 v5 (no manifest) refuses the larger one */ ti.hwnd = hw; ti.uId = i + 1; ti.rect = hr[i];
            SendMessageW(htip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
        }
    }
}
static void status_paint(HDC dc)
{
    RECT c, r; HBRUSH b; HPEN pen, op; int y, x; HFONT of;
    GetClientRect(hw, &c);
    if (fullscr) return;
    y = c.bottom - SH;
    r = c; r.top = y;
    b = CreateSolidBrush(rgbc(C_BAR)); FillRect(dc, &r, b); DeleteObject(b);
    pen = CreatePen(PS_SOLID, 1, rgbc(C_LINE)); op = SelectObject(dc, pen);
    MoveToEx(dc, 0, y, 0); LineTo(dc, c.right, y);
    xi_draw(dc, &xi_srv, hr[H_SRV].left + 6, y + (SH - 16) / 2, act || mock ? C_GREEN : tconnecting ? C_ORANGE : C_RED);
    xi_draw(dc, &xi_disp, hr[H_RES].left + 6, y + (SH - 14) / 2, sess_w ? C_ORANGE : C_BLUE);
    {   int i, any = 0, a = ACT_IDLE;            /* blinking green — transfers, orange — a folder syncing */
        for (i = 0; i < nud; i++) if (uds[i].passed) { any++; if (uds[i].act > a) a = uds[i].act; }
        xi_draw(dc, &xi_flash, hr[H_USB].left + 6, y + (SH - 12) / 2, !usb_running() ? C_LINE :
                a && blink ? (a == ACT_IO ? C_GREEN : C_ORANGE) : any ? C_BLUE : C_GREY);
        if (any) {
            char t[8]; RECT q; HFONT f0 = SelectObject(dc, ufont);
            snprintf(t, sizeof t, "%d", any); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, rgbc(C_TEXT));
            SetRect(&q, hr[H_USB].left + 32, y, hr[H_USB].right, c.bottom);
            DrawTextA(dc, t, -1, &q, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX); SelectObject(dc, f0);
        }
    }
    xi_draw(dc, card_in ? &xi_cin : &xi_cout, hr[H_CARD].left + 6, y + (SH - 13) / 2, card_rdr >= 0 ? C_BLUE : C_GREY);
    x = hr[H_CARD].right + 2;
    if (mic_live) { xi_draw(dc, &xi_mic, hr[H_MIC].left + 6, y + (SH - 16) / 2, mic_on && mic_fd >= 0 ? C_RED : C_GREY); x = hr[H_MIC].right + 2; }
    x += 4;
    MoveToEx(dc, x, y + 5, 0); LineTo(dc, x, y + SH - 4);
    SelectObject(dc, op); DeleteObject(pen);
    x += 8;
    of = SelectObject(dc, ufont); SetBkMode(dc, TRANSPARENT);
    if (dtu_shown) {
        char e[40]; snprintf(e, sizeof e, _("Error %d D"), dtu_shown);
        SetTextColor(dc, rgbc(C_ERR)); r.left = x; r.right = x + 110; r.top = y; r.bottom = c.bottom;
        DrawTextW(dc, wz(e), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        x += 118;
    }
    if (msg[0]) {
        SetTextColor(dc, rgbc(msg_warn ? C_ERR : C_MSG)); r.left = x; r.right = c.right - 4; r.top = y; r.bottom = c.bottom;
        DrawTextW(dc, wz(msg), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(dc, of);
}
static void ui_status_redraw(void)
{
    RECT c;
    if (!hw) return;
    status_layout();
    GetClientRect(hw, &c); c.top = c.bottom - SH;
    InvalidateRect(hw, &c, FALSE);
}
static void ui_msg(const char *f, ...)
{
    va_list ap; va_start(ap, f); vsnprintf(msg, sizeof msg, f, ap); va_end(ap);
    msg_warn = 0; msg_t = now(); fprintf(stderr, "status: %s\n", msg);
    ui_status_redraw();
}
static void ui_warn(const char *f, ...)
{
    va_list ap; va_start(ap, f); vsnprintf(msg, sizeof msg, f, ap); va_end(ap);
    msg_warn = 1; msg_t = now(); fprintf(stderr, "status (warning): %s\n", msg);
    ui_status_redraw();
}
static int card_is(int i);
static int card_cur(void);
static WCHAR *tip_text(int kind)              /* the tooltip of a status bar item */
{
    char t[1200]; int n = 0;
    t[0] = 0;
    if (kind == H_SRV)
        n += snprintf(t + n, sizeof t - n, _("Terminal (pseudo-MAC %s): %s"), SN, act || mock ? _("connected") : _("connecting…")),
        n += snprintf(t + n, sizeof t - n, "\n%s", srvname);
    else if (kind == H_RES) {
        n += snprintf(t + n, sizeof t - n, _("Resolution %dx%d"), W, H);
        if (sess_w) n += snprintf(t + n, sizeof t - n, "\n"), n += snprintf(t + n, sizeof t - n, _("The session: %dx%d (started with another resolution)"), sess_w, sess_h);
        n += snprintf(t + n, sizeof t - n, "\n%s", _("A session keeps the resolution it started with;"));
        n += snprintf(t + n, sizeof t - n, "\n%s", _("a new one applies after logout. Click: choose"));
    } else if (kind == H_USB) {
        int i; char sz[40];
        if (!usb_running()) n += snprintf(t + n, sizeof t - n, "%s", _("USB passthrough is off (srusb)"));
        else if (!nud && !nfo) n += snprintf(t + n, sizeof t - n, "%s", _("No USB drives on this computer"));
        for (i = 0; i < nud && n < (int)sizeof t - 300; i++) {
            if (!strcmp(uds[i].kind, "dir")) continue;
            fmt_size(uds[i].size, sz, sizeof sz);
            n += snprintf(t + n, sizeof t - n, "%s%s%s — %s%s\n", n ? "\n" : "", uds[i].name, !strcmp(uds[i].kind, "cd") ? " (CD/DVD)" : "",
                          uds[i].passed ? _("in the session") : _("on this computer"),
                          uds[i].passed && uds[i].drain ? _(": waiting until the session has written everything — do not unplug") :
                          uds[i].passed && uds[i].act == ACT_IO ? _(": transfers") : "");
            n += snprintf(t + n, sizeof t - n, _("    serial %s  ·  %s"), uds[i].serial[0] ? uds[i].serial : "—", uds[i].vp);
            n += snprintf(t + n, sizeof t - n, ", %s", sz);
        }
        for (i = 0; i < nfo && n < (int)sizeof t - 300; i++) {
            const char *as[] = { "", _(": transfers"), _(": the session's changes are being written to the folder"),
                                 _(": being plugged in again (the folder has changed)") };
            struct ud *u = folder_ud(i);
            if (n) n += snprintf(t + n, sizeof t - n, "\n");
            if (u && u->passed) {
                fmt_size(u->size, sz, sizeof sz);
                n += snprintf(t + n, sizeof t - n, _("%s (folder) — in the session%s"), folder_show(i),
                              u->drain ? _(": given back once the session has written everything") : as[u->act & 3]);
                n += snprintf(t + n, sizeof t - n, "\n"); n += snprintf(t + n, sizeof t - n, _("    serial %s  ·  volume %s"), fos[i].serial, sz);
            } else {
                n += snprintf(t + n, sizeof t - n, _("%s (folder) — %s"), folder_show(i), folder_ok(i) ? _("on this computer") : _("no such folder"));
                n += snprintf(t + n, sizeof t - n, "\n"); n += snprintf(t + n, sizeof t - n, _("    serial %s"), fos[i].serial);
            }
        }
    } else if (kind == H_CARD) {
        if (!card_in) n += snprintf(t + n, sizeof t - n, "%s", _("No card in the terminal"));
        else if (card_rdr >= 0) n += snprintf(t + n, sizeof t - n, _("Physical card: %s"), rds[card_rdr].name),
                                n += snprintf(t + n, sizeof t - n, "\n%s.%s", CARD, CARDID);
        else {
            int i; const char *nm = "";
            for (i = 0; i < ncd; i++) if (card_is(i)) nm = cds[i].name;
            n += snprintf(t + n, sizeof t - n, _("Virtual card%s%s"), nm[0] ? ": " : "", nm);
            n += snprintf(t + n, sizeof t - n, "\n%s.%s", CARD, CARDID);
        }
    } else if (kind == H_MIC) {
        n += snprintf(t + n, sizeof t - n, "%s\n%s", _("The session records sound"),
                      !mic_on ? _("Silence: the microphone of this computer is off (menu Server)") :
                      mic_fd < 0 ? _("Silence: no sound from this computer (parec, SR_MIC)") : _("From the microphone of this computer"));
    } else if (kind == H_CODE) {
        n += snprintf(t + n, sizeof t - n, _("DTU code %d D"), dtu_shown);
        n += snprintf(t + n, sizeof t - n, "\n%s", dtu_shown == 22 ? _("The server refuses the connection: Sun Ray services do not listen on 7009") :
                 dtu_shown == 27 ? _("No server answers: no route, a timeout or an unknown name") :
                 dtu_shown == 24 ? _("The server has dropped the connection: connecting again") :
                 dtu_shown == 26 && udp_none() ? _("Connected, but nothing comes from the server over UDP: Windows Firewall blocks it? Allow srclient.exe incoming connections (UDP)") :
                 dtu_shown == 26 ? _("Connected, the session draws nothing (no X server for it?)") :
                 dtu_shown == 6 ? _("The server denies this terminal or card access") : "");
    }
    return wz(t);
}

/* ---------- menus ---------- */
static void mitem(HMENU m, UINT id, UINT fl, const char *text, const char *key)
{
    char t[400];
    snprintf(t, sizeof t, key && *key ? "%s\t%s" : "%s", text, key ? key : "");
    AppendMenuW(m, MF_STRING | fl, id, wz(t));
}
/* a section title, as srui.c F_HDR: smaller and grey, not chosen — drawn by the window (WM_DRAWITEM) */
static WCHAR mhs[64][160]; static int nmh;
static void mhead(HMENU m, const char *text)
{
    WCHAR *w = mhs[nmh++ & 63];
    MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 160);
    AppendMenuW(m, MF_OWNERDRAW | MF_DISABLED, 0, (LPCWSTR)w);
}
static int mhead_measure(MEASUREITEMSTRUCT *mi)
{
    HDC dc; HFONT of; SIZE z; TEXTMETRICW tm;
    if (mi->CtlType != ODT_MENU || !mi->itemData) return 0;
    dc = GetDC(hw); of = SelectObject(dc, sfont);
    GetTextExtentPoint32W(dc, (WCHAR *)mi->itemData, wcslen((WCHAR *)mi->itemData), &z); GetTextMetricsW(dc, &tm);
    SelectObject(dc, of); ReleaseDC(hw, dc);
    mi->itemWidth = z.cx + MulDiv(10, SH, 26); mi->itemHeight = tm.tmHeight + MulDiv(8, SH, 26);
    return 1;
}
static int mhead_draw(DRAWITEMSTRUCT *di)
{
    HFONT of; RECT r = di->rcItem;
    if (di->CtlType != ODT_MENU || !di->itemData) return 0;
    FillRect(di->hDC, &r, GetSysColorBrush(COLOR_MENU));
    of = SelectObject(di->hDC, sfont); SetBkMode(di->hDC, TRANSPARENT); SetTextColor(di->hDC, GetSysColor(COLOR_GRAYTEXT));
    r.left += MulDiv(10, SH, 26); r.top += MulDiv(5, SH, 26);
    DrawTextW(di->hDC, (WCHAR *)di->itemData, -1, &r, DT_SINGLELINE | DT_NOPREFIX | DT_TOP);
    SelectObject(di->hDC, of);
    return 1;
}
static const char *card_label(int i)
{
    static char b[300];
    snprintf(b, sizeof b, cds[i].name[0] ? "%s (%s)" : "%s%s", cds[i].name[0] ? cds[i].name : cds[i].tok, cds[i].name[0] ? cds[i].tok : "");
    return b;
}
static int card_is(int i)                     /* card i is the one stated (CARD.CARDID, not a reader's) */
{
    char t[300]; snprintf(t, sizeof t, "%s.%s", CARD, CARDID);
    return card_rdr < 0 && !strcmp(t, cds[i].tok);
}
static void menu_fill(HMENU m, int which)
{
    int i; char t[300];
    while (GetMenuItemCount(m) > 0) DeleteMenu(m, 0, MF_BYPOSITION);
    switch (which) {
    case MN_SRV:
        mitem(m, IDM_RECONNECT, 0, _("Reconnect"), 0);
        mitem(m, IDM_SERVER, 0, _("Another server…"), 0);
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        mitem(m, IDM_MACNET, (sn_pernet ? MF_CHECKED : 0) | (sn_auto ? 0 : MF_GRAYED), _("A pseudo-MAC of its own for each network"), 0);
        snprintf(t, sizeof t, _("Pass the pseudo-MAC to the session (%s)"), SN); mitem(m, IDM_MACTYPE, SN[0] ? 0 : MF_GRAYED, t, 0);
        snprintf(t, sizeof t, _("Pass the pseudo-MAC to the clipboard (%s)"), SN); mitem(m, IDM_MACCLIP, SN[0] ? 0 : MF_GRAYED, t, 0);
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        mitem(m, IDM_MIC, mic_on ? MF_CHECKED : 0, _("The microphone of this computer to the session"), 0);
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        mitem(m, IDM_EXIT, 0, _("Exit"), 0);
        break;
    case MN_KBD:
        mitem(m, IDM_PASTE, 0, _("Pass the clipboard to the session"), "Ctrl+Alt+Shift+V");
        mitem(m, IDM_LSYNC, lsync ? MF_CHECKED : 0, _("Synchronize the keyboard layout"), 0);
        mitem(m, IDM_LFLIP, lsync ? 0 : MF_GRAYED, _("Fix a layout synchronization failure"), "Ctrl+Alt+Shift+K");
        break;
    case MN_USB: {
        int g, k = 0; char sz[40];
        mhead(m, _("USB drives of this computer"));
        for (i = 0; i < nud; i++) k += strcmp(uds[i].kind, "dir") != 0;
        if (!usb_running()) mitem(m, 0, MF_GRAYED, _("USB passthrough is off (srusb)"), 0);
        else if (!k) mitem(m, 0, MF_GRAYED, _("No USB drives on this computer"), 0);
        for (g = 0; g < 2; g++) {                /* flash drives, then CD/DVD under their own title */
            int any = 0;
            for (i = 0; i < nud && i < 32; i++) {
                if (!strcmp(uds[i].kind, "dir") || (g == 1) != !strcmp(uds[i].kind, "cd")) continue;
                if (!any++ && g) { AppendMenuW(m, MF_SEPARATOR, 0, 0); mhead(m, _("USB CD/DVD drives")); }
                fmt_size(uds[i].size, sz, sizeof sz);
                snprintf(t, sizeof t, "%s%s", uds[i].name, uds[i].passed && uds[i].drain ? _(" — waiting until the session has written") : "");
                mitem(m, IDM_USB + i, uds[i].passed && !uds[i].drain ? MF_CHECKED : 0, t, sz);
            }
        }
        if (nfo) { AppendMenuW(m, MF_SEPARATOR, 0, 0); mhead(m, _("Folders of this computer")); }
        for (i = 0; i < nfo && i < 32; i++) {
            struct ud *u = folder_ud(i); int ok = folder_ok(i), on = u && u->passed, dr = on && u->drain;
            snprintf(t, sizeof t, "%s%s%s", folder_show(i), ok ? "" : _(" (no folder)"), dr ? _(" — waiting until the session has written") : "");
            mitem(m, IDM_FOLDER + i, (on && !dr ? MF_CHECKED : 0) | ((!ok && !on) || !usb_running() ? MF_GRAYED : 0), t, fos[i].serial);
        }
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        mitem(m, IDM_DIR, usb_running() ? 0 : MF_GRAYED, _("Pass a folder…"), 0);
        {   HMENU d = CreatePopupMenu();
            for (i = 0; i < nfo && i < 32; i++) mitem(d, IDM_FDEL + i, 0, folder_show(i), 0);
            AppendMenuW(m, MF_POPUP | MF_STRING | (nfo ? 0 : MF_GRAYED), (UINT_PTR)d, wz(_("Remove a folder from the list")));
        }
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        mitem(m, IDM_USB_AUTO, (usb_auto ? MF_CHECKED : 0) | (usb_running() ? 0 : MF_GRAYED), _("Pass newly plugged drives to the session"), 0);
        mitem(m, IDM_USB_SINK, (usb_sink ? MF_CHECKED : 0) | (usb_running() ? 0 : MF_GRAYED), _("Prevent a server failure on a sudden drive removal (by faking the drive)"), 0);
        mitem(m, IDM_USB_ADMIN, usb_admin ? MF_CHECKED : 0, _("Drives: with the rights of an administrator (Windows asks)"), 0);
        break; }
    case MN_CARDS: {                         /* as in srui.c: virtual cards, readers, out, create / destroy */
        int cc = card_cur();
        mhead(m, _("Virtual cards"));
        if (!ncd) mitem(m, 0, MF_GRAYED, _("none (create one)"), 0);
        for (i = 0; i < ncd; i++) mitem(m, IDM_CARDS + i, MFT_RADIOCHECK | (i == cc ? MF_CHECKED : 0), card_label(i), 0);
        mhead(m, _("Card readers of this computer"));
        if (!nrd) mitem(m, 0, MF_GRAYED, _("none (PC/SC)"), 0);
        for (i = 0; i < nrd && i < 8; i++)
            mitem(m, IDM_RDRS + i, MFT_RADIOCHECK | (card_in && card_rdr == i ? MF_CHECKED : 0) | (rds[i].present ? 0 : MF_GRAYED),
                  rds[i].name, rds[i].present ? rds[i].type : _("no card"));
        for (i = 0; i < nrd && i < 8; i++) if (rds[i].present && rds[i].id[0]) {
            snprintf(t, sizeof t, _("Copy the card of %s…"), rds[i].name); mitem(m, IDM_RCOPY + i, 0, t, 0);
        }
        if (nrd) {
            mitem(m, IDM_RDRAUTO, rdr_auto ? MF_CHECKED : 0, _("A card put into a reader: into the session"), 0);
            mitem(m, IDM_RMODE, MFT_RADIOCHECK | (!rdr_asis ? MF_CHECKED : 0), _("Pass an adapted card (by its number)"), 0);
            mitem(m, IDM_RMODE + 1, MFT_RADIOCHECK | (rdr_asis ? MF_CHECKED : 0), _("Pass the card as is"), 0);
        }
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        if (cc >= 0) snprintf(t, sizeof t, _("Remove the inserted card (%s)"), cds[cc].name[0] ? cds[cc].name : cds[cc].tok);
        else if (card_in && card_rdr >= 0 && card_rdr < nrd) snprintf(t, sizeof t, _("Remove the inserted card (reader %s)"), rds[card_rdr].name);
        else if (card_in) snprintf(t, sizeof t, _("Remove the inserted card (%s.%s)"), CARD, CARDID);
        else snprintf(t, sizeof t, "%s", _("No card inserted"));
        mitem(m, IDM_CARDOUT, card_in ? 0 : MF_GRAYED, t, "Ctrl+Alt+Shift+C");
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        {   HMENU a = CreatePopupMenu(), d = CreatePopupMenu();
            for (i = 0; i < NCTYPES; i++) { snprintf(t, sizeof t, "%s…", CTYPES[i]); mitem(a, IDM_CNEW + i, 0, t, 0); }
            for (i = 0; i < ncd; i++) { snprintf(t, sizeof t, "%s…", card_label(i)); mitem(d, IDM_CDEL + i, 0, t, 0); }
            AppendMenuW(m, MF_POPUP | MF_STRING, (UINT_PTR)a, wz(_("Create a virtual card")));
            AppendMenuW(m, MF_POPUP | MF_STRING | (ncd ? 0 : MF_GRAYED), (UINT_PTR)d, wz(_("Destroy a virtual card")));
        }
        break; }
    case MN_VIEW:
        mitem(m, IDM_FULL, fullscr ? MF_CHECKED : 0, _("Full screen"), "Ctrl+Alt+Shift+F");
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        for (i = 0; i < NRES; i++) {
            snprintf(t, sizeof t, "%d×%d", RES[i][0], RES[i][1]);
            mitem(m, IDM_RES + i, RES[i][0] == W && RES[i][1] == H ? MF_CHECKED : 0, t, 0);
        }
        break;
    case MN_HELP:
        mitem(m, IDM_LANG_ENV, !lang_set[0] ? MF_CHECKED : 0, _("As in the settings of the environment"), lang_name(lang_env));
        mitem(m, IDM_LANG_EN, !strcmp(lang_set, "en") ? MF_CHECKED : 0, "English", 0);
        for (i = 0; i < nlng; i++) mitem(m, IDM_LANGS + i, !strcmp(lang_set, lngs[i].code) ? MF_CHECKED : 0, lngs[i].name, 0);
        AppendMenuW(m, MF_SEPARATOR, 0, 0);
        mitem(m, IDM_CODES, 0, _("DTU error codes"), 0);
        mitem(m, IDM_ABOUT, 0, _("About…"), 0);
        break;
    }
}
static const char *mb_title(int i)
{
    return i == MN_SRV ? _("Server") : i == MN_KBD ? _("Keyboard") : i == MN_USB ? _("Storage") : i == MN_CARDS ? _("Cards") :
           i == MN_VIEW ? _("Display") : "?";
}
static void menus_build(void)
{
    HMENU old = hmenu; int i;
    hmenu = CreateMenu();
    for (i = 0; i < NMN; i++) {
        HMENU p = CreatePopupMenu(); MENUINFO mi;
        memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi; mi.fMask = MIM_MENUDATA; mi.dwMenuData = i;
        SetMenuInfo(p, &mi);
        menu_fill(p, i);
        AppendMenuW(hmenu, MF_POPUP | MF_STRING, (UINT_PTR)p, wz(mb_title(i)));
    }
    if (!fullscr && !kiosk) SetMenu(hw, hmenu);
    if (old) DestroyMenu(old);
}
/* the debug channel: "menu N[.K]" — the items of menu N (its submenu K) as when it opens: TEXT [*: checked, -: grey, >: a submenu] | ... */
static void win_menu_dump(int n, int sub, char *o, int sz)
{
    HMENU m = GetSubMenu(hmenu, n); int i, k = 0, c;
    o[0] = 0;
    if (!m) { snprintf(o, sz, "no menu %d", n); return; }
    SendMessageW(hw, WM_INITMENUPOPUP, (WPARAM)m, n);   /* as Windows does when it opens */
    if (sub >= 0) {                            /* N.K: its submenu K, opened the same way */
        if (!(m = GetSubMenu(m, sub))) { snprintf(o, sz, "no submenu %d.%d", n, sub); return; }
        SendMessageW(hw, WM_INITMENUPOPUP, (WPARAM)m, sub);
    }
    c = GetMenuItemCount(m);
    for (i = 0; i < c && k < sz - 200; i++) {
        MENUITEMINFOW mi; WCHAR t[300]; char u[600];
        memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi; mi.fMask = MIIM_STRING | MIIM_STATE | MIIM_FTYPE | MIIM_SUBMENU | MIIM_DATA;
        mi.dwTypeData = t; mi.cch = 300; t[0] = 0;
        GetMenuItemInfoW(m, i, TRUE, &mi);
        if (mi.fType & MFT_OWNERDRAW && mi.dwItemData) swprintf(t, 300, L"# %ls", (WCHAR *)mi.dwItemData);   /* a section title */
        WideCharToMultiByte(CP_UTF8, 0, t, -1, u, sizeof u, 0, 0);
        k += snprintf(o + k, sz - k, "%s%s%s%s%s", i ? " | " : "", mi.fType & MFT_SEPARATOR ? "---" : u,
                      mi.fState & MFS_CHECKED ? " [*]" : "", mi.fState & MFS_GRAYED ? " [-]" : "", mi.hSubMenu ? " [>]" : "");
    }
}
static void ui_menu_key(void)                 /* the whole menu at the pointer (also in full screen) */
{
    POINT p; HMENU m = CreatePopupMenu(); int i;
    for (i = 0; i < NMN; i++) AppendMenuW(m, MF_POPUP | MF_STRING, (UINT_PTR)GetSubMenu(hmenu, i), wz(mb_title(i)));
    GetCursorPos(&p);
    SetForegroundWindow(hw);
    TrackPopupMenu(m, TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, 0, hw, 0);
    while (GetMenuItemCount(m) > 0) RemoveMenu(m, 0, MF_BYPOSITION);   /* the submenus stay the bar's */
    DestroyMenu(m);
}

/* ---------- cards ---------- */
static int card_cur(void)                     /* the inserted virtual card in the list, -1 */
{
    int i;
    if (!card_in || card_rdr >= 0) return -1;
    for (i = 0; i < ncd; i++) if (card_is(i)) return i;
    return -1;
}
static void card_put(const char *tok)         /* at once, or (another card in) after the current one is out */
{
    const char *dot = strchr(tok, '.');
    if (!dot) return;
    if (card_in) { card(0); snprintf(card_swap_tok, sizeof card_swap_tok, "%s", tok); card_swap_t = now() + 2; return; }
    snprintf(CARD, sizeof CARD, "%.*s", (int)(dot - tok), tok); snprintf(CARDID, sizeof CARDID, "%s", dot + 1);
    card(1);
}
static void card_out(void)
{
    if (!card_in) return;
    card(0); card_rdr = -1; ui_msg("%s", _("Card removed"));
}
static void card_insert(int i)                /* the inserted one chosen again: removed */
{
    if (i < 0 || i >= ncd) return;
    if (i == card_cur()) { card_out(); return; }
    card_rdr = -1; card_put(cds[i].tok);
    ui_msg(_("Card inserted: %s"), card_label(i));
}
static void card_toggle(void) { card(!card_in); }   /* Ctrl+Alt+Shift+C, as srui.c A_CARD_TGL */
static void card_from_reader(int r)
{
    char tok[200];
    if (r < 0 || r >= nrd || !rds[r].present) return;
    card_rdr = r;
    snprintf(tok, sizeof tok, "%s.%s", rds[r].type[0] ? rds[r].type : "Asyncunknown", rds[r].id[0] ? rds[r].id : "0");
    card_put(tok);
    if (card_in || card_swap_t > 0) ui_msg(_("The card of %s: in the session"), rds[r].name);
    else ui_warn(_("The card of %s: no connection to it (another program has it?)"), rds[r].name);
}
static void rdr_inserted(int r)
{
    if (rdr_auto) card_from_reader(r);
    else ui_msg(_("A card in %s: Cards — to put it into the session"), rds[r].name);
}
static void rdr_removed(int r)
{
    if (card_rdr != r) return;
    if (card_swap_t > 0) { card_swap_t = 0; card_rdr = -1; }
    if (card_in) { card(0); ui_msg(_("The card is out of %s: out of the session too"), rds[r].name); }
}
static void ui_card_changed(void) { ui_status_redraw(); }

/* ---------- the window ---------- */
static void ui_layout(void)                   /* the client area: W x H and the status bar */
{
    RECT r, c; DWORD st, ex;
    if (!hw) return;
    if (fullscr) {
        GetClientRect(hw, &c); ox = (c.right - W) / 2; oy = (c.bottom - H) / 2;
        if (ox < 0) ox = 0;
        if (oy < 0) oy = 0;
    } else {
        ox = oy = 0;
        st = GetWindowLongW(hw, GWL_STYLE); ex = GetWindowLongW(hw, GWL_EXSTYLE);
        SetRect(&r, 0, 0, W, H + SH);
        AdjustWindowRectEx(&r, st, GetMenu(hw) != 0, ex);
        SetWindowPos(hw, 0, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    status_layout();
    InvalidateRect(hw, 0, TRUE);
}
static void ui_fullscreen(int on)
{
    static WINDOWPLACEMENT wp; static LONG st;
    on = !!on;
    if (on == fullscr || !hw) return;
    fullscr = on;
    if (on) {
        MONITORINFO mi;
        wp.length = sizeof wp; GetWindowPlacement(hw, &wp); st = GetWindowLongW(hw, GWL_STYLE);
        SetMenu(hw, 0);
        SetWindowLongW(hw, GWL_STYLE, (st & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        mi.cbSize = sizeof mi; GetMonitorInfoW(MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowPos(hw, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(hw, GWL_STYLE, st);
        if (!kiosk) SetMenu(hw, hmenu);
        SetWindowPlacement(hw, &wp);
        SetWindowPos(hw, 0, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    }
    ui_layout();
}
static void ui_paste(int why, int n)
{
    if (why == PC_QUEUED) ui_msg(_("Pasting %d characters (Esc: stop)"), n);
    else ui_msg(_("Paste stopped (%s): %d characters not typed"),
                why == PC_KEY ? _("a key") : why == PC_CARD ? _("card") :
                why == PC_SESSION ? _("another session") : _("connection lost"), n);
}
static void ui_mic(int on)
{
    if (on) ui_msg("%s", mic_on ? (mic_fd >= 0 ? _("The session records: the microphone of this computer is on")
                                             : _("The session records: no sound from this computer, silence"))
                              : _("The session records: the microphone is off, silence"));
    else ui_msg("%s", _("The session has stopped recording"));
}
static void ui_session_size(void)
{
    if (sess_w) ui_msg(_("The session is %dx%d: it started with another resolution (Window size: as the session)"), sess_w, sess_h);
    ui_status_redraw();
}
static void res_choose(int w, int h)
{
    char v[32]; snprintf(v, sizeof v, "%dx%d", w, h); conf_set("resolution", v);
    set_resolution(w, h);
}
static int udp_none(void)                     /* no UDP from the server at all (the firewall: inbound UDP) */
{
    int i;
    for (i = 0; i < NCONN; i++) if (conns[i].a.sin_port) return 0;
    return 1;
}
static void ui_tick(double t)
{
    static double last;
    leave_tick(t);
    if (!usb_tried && !kiosk && srvname[0] && SN[0] && !sn_busy) {
        usb_tried = 1; usb_start(0); folders_repass(); ui_status_redraw();
    }
    if (usb_restart_t && t >= usb_restart_t && !usb_running()) {
        int k;
        usb_restart_t = 0; usb_start(0);
        for (k = 0; k < nrepass; k++) if (path_abs(usb_repass[k])) { usb_cmd("dir %s", usb_repass[k]); usb_repass[k][0] = 0; }
        ui_status_redraw();
    }
    if (usb_elev == 2) {                      /* elevated srusb started */
        InterlockedExchange(&usb_elev, 0); usb_proc = usb_eproc; usb_eproc = 0;
    } else if (usb_elev == 3) {
        InterlockedExchange(&usb_elev, 0);
        if (usb_lsn != INVALID_SOCKET) { closesocket(usb_lsn); usb_lsn = INVALID_SOCKET; }
        usb_admin = 0; conf_set("usb_admin", 0);
        ui_warn("%s", _("Windows did not give srusb the rights of an administrator: folders only"));
        usb_start(0); folders_repass(); ui_status_redraw();
    }
    {   static double bt; int i, a = 0;          /* the drives icon blinks while a drive is active */
        for (i = 0; i < nud; i++) if (uds[i].passed && uds[i].act) a = 1;
        if ((a || blink) && t - bt >= 0.35) { bt = t; blink = a ? !blink : 0; ui_status_redraw(); }
    }
    if (msg[0] && t - msg_t > 10) { msg[0] = 0; msg_warn = 0; ui_status_redraw(); }
    if (t - last > 1) {                       /* the code a DTU would show: once it holds 3 s */
        static int cand; static double cand_t; int c, old = dtu_shown;
        c = tsock < 0 || tconnecting ? dtu_fail : dtu_denied ? 6 : !act ? 26 : 0;
        if (c != cand) { cand = c; cand_t = t; }
        dtu_shown = cand && t - cand_t >= 3 ? cand : 0;
        if (dtu_shown != old) {
            ui_status_redraw();
            if (dtu_shown == 26 && udp_none())
                ui_warn("%s", _("No screen from the server: Windows Firewall blocks incoming UDP? Allow srclient.exe"));
        }
        last = t;
    }
    win_audio_reap();
}
static void doc_open(int code)                /* doc\dtu-codes.LANG.html next to the program */
{
    char d[MAX_PATH], f[MAX_PATH + 80], *s;
    GetModuleFileNameA(0, d, sizeof d);
    if ((s = strrchr(d, '\\'))) *s = 0;
    snprintf(f, sizeof f, "%s\\doc\\dtu-codes.%s.html", d, ru ? "ru" : "en");
    if (GetFileAttributesA(f) == INVALID_FILE_ATTRIBUTES) { ui_msg(_("No page %s"), f); return; }
    if (code) {                               /* with the anchor: a file:// URL */
        char u[MAX_PATH + 120]; int i, k = 0;
        k = snprintf(u, sizeof u, "file:///");
        for (i = 0; f[i] && k < (int)sizeof u - 8; i++) u[k++] = f[i] == '\\' ? '/' : f[i];
        snprintf(u + k, sizeof u - k, "#c%d", code);
        ShellExecuteA(0, "open", u, 0, 0, SW_SHOWNORMAL);
    } else ShellExecuteA(0, "open", f, 0, 0, SW_SHOWNORMAL);
}

static void net_once(long us);
static int modal;                             /* in a loop of Windows: the network from WM_TIMER */
static void modal_enter(void) { if (!modal++) SetTimer(hw, 1, 4, 0); }
static void modal_exit(void) { if (modal && !--modal) KillTimer(hw, 1); }
/* virtual cards: TYPE.<16 random hex>, the token to the clipboard (to register it on the server) */
static void card_add(const char *tok, const char *name)
{
    char l[600];
    if (ncd >= 64) return;
    snprintf(cds[ncd].tok, sizeof cds[ncd].tok, "%s", tok); snprintf(cds[ncd].name, sizeof cds[ncd].name, "%s", name);
    ncd++; cards_save();
    clip_set(tok, strlen(tok));
    fprintf(stderr, "card created: %s %s\n", tok, name);
    ui_msg(_("Card created: %s (the token is in the clipboard)"), tok);
    snprintf(l, sizeof l, _("Card %s created: %s"), name[0] ? name : "", tok);
    snprintf(l + strlen(l), sizeof l - strlen(l), "\n\n%s\n", _("The token is in the clipboard. Register it for a user:"));
    snprintf(l + strlen(l), sizeof l - strlen(l), _("Register on the server: token %s"), tok);
    modal_enter(); MessageBoxW(hw, wz(l), wz(_("Create a virtual card")), MB_OK | MB_ICONINFORMATION); modal_exit();
}
static void card_new(int type, const char *name)
{
    unsigned char r[8]; char tok[100], *p; int i; HCRYPTPROV cp;
    if (!CryptAcquireContextW(&cp, 0, 0, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) return;
    CryptGenRandom(cp, 8, r); CryptReleaseContext(cp, 0);
    p = tok + sprintf(tok, "%s.", CTYPES[type < NCTYPES ? type : 0]);
    for (i = 0; i < 8; i++) p += sprintf(p, "%02x", r[i]);
    card_add(tok, name);
}
static void card_delete(int i)
{
    char l[600];
    if (i < 0 || i >= ncd) return;
    snprintf(l, sizeof l, _("Destroy the virtual card %s?"), card_label(i));
    snprintf(l + strlen(l), sizeof l - strlen(l), "\n%s", _("Its registration on the server stays."));
    modal_enter(); i = MessageBoxW(hw, wz(l), wz(_("Destroy a virtual card")), MB_YESNO | MB_ICONQUESTION) == IDYES ? i : -1; modal_exit();
    if (i < 0) return;
    if (i == card_cur()) card(0);
    ui_msg(_("Virtual card destroyed: %s"), card_label(i));
    memmove(cds + i, cds + i + 1, (ncd - i - 1) * sizeof *cds); ncd--;
    cards_save();
}
/* the input box: the server's address, a new card's name */
static LRESULT CALLBACK in_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_COMMAND && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL)) {
        if (LOWORD(w) == IDOK) {
            WCHAR b[256]; GetDlgItemTextW(h, 100, b, 256);
            if (in_card >= 0 || in_copy >= 0) {
                char nm[256]; WideCharToMultiByte(CP_UTF8, 0, b, -1, nm, sizeof nm, 0, 0);
                if (in_card >= 0) card_new(in_card, nm);
                else if (in_copy < nrd) { char tok[200]; snprintf(tok, sizeof tok, "%s.%s", rds[in_copy].type, rds[in_copy].id); card_add(tok, nm); }
            }
            else {
                WideCharToMultiByte(CP_UTF8, 0, b, -1, server_in, sizeof server_in, 0, 0);
                if (server_in[0]) server_set = 1;
            }
        }
        DestroyWindow(h); return 0;
    }
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { hin = 0; if (in_card < 0 && in_copy < 0 && !server_set && !hw) quit = 1; in_card = in_copy = -1; return 0; }
    return DefWindowProcW(h, m, w, l);
}
static void input_box(const char *head, const char *prompt, const char *init)
{
    static int reg; HWND e, s, ok, cn; RECT r; int dw = 420, dh = 150;
    if (hin) { SetForegroundWindow(hin); return; }
    if (!reg) {
        WNDCLASSW wc; memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = in_proc; wc.hInstance = GetModuleHandleW(0); wc.hCursor = LoadCursor(0, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.lpszClassName = L"SrInput"; RegisterClassW(&wc); reg = 1;
    }
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
    hin = CreateWindowExW(WS_EX_DLGMODALFRAME, L"SrInput", wz(head), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                          (r.left + r.right - dw) / 2, (r.top + r.bottom - dh) / 2, dw, dh, hw, 0, GetModuleHandleW(0), 0);
    s = CreateWindowW(L"STATIC", wz(prompt), WS_CHILD | WS_VISIBLE, 12, 12, dw - 36, 20, hin, 0, 0, 0);
    e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wz(init ? init : ""), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                        12, 36, dw - 36, 24, hin, (HMENU)100, 0, 0);
    ok = CreateWindowW(L"BUTTON", wz(in_card >= 0 || in_copy >= 0 ? _("Create") : _("Connect")), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, dw - 220, 72, 96, 28, hin, (HMENU)IDOK, 0, 0);
    cn = CreateWindowW(L"BUTTON", wz(_("Cancel")), WS_CHILD | WS_VISIBLE | WS_TABSTOP, dw - 116, 72, 92, 28, hin, (HMENU)IDCANCEL, 0, 0);
    SendMessageW(s, WM_SETFONT, (WPARAM)ufont, 0); SendMessageW(e, WM_SETFONT, (WPARAM)ufont, 0);
    SendMessageW(ok, WM_SETFONT, (WPARAM)ufont, 0); SendMessageW(cn, WM_SETFONT, (WPARAM)ufont, 0);
    SendMessageW(e, EM_SETSEL, 0, -1); SetFocus(e);
}
static void server_switch(const char *name)
{
    struct hostent *he;
    conf_set("server", name);
    memset(conns, 0, sizeof conns); cc = act = 0;
    if ((he = gethostbyname(name))) {
        memcpy(&srv.sin_addr, he->h_addr, 4); srvarg[0] = 0;
        snprintf(srvname, sizeof srvname, "%s", inet_ntoa(srv.sin_addr));
    } else { snprintf(srvarg, sizeof srvarg, "%s", name); snprintf(srvname, sizeof srvname, "%s", name); }
    connect_7009(); title();
    if (usb_tried) { usb_stop(); usb_start(0); folders_repass(); }   /* USB to the new server */
    ui_msg(_("Server: %s"), srvname);
}
static void command(int id)
{
    char t[600];
    if (id >= IDM_CARDS && id < IDM_CARDS + ncd) { card_insert(id - IDM_CARDS); return; }
    if (id >= IDM_RCOPY && id < IDM_RCOPY + 8 && id - IDM_RCOPY < nrd) {
        char l[300], l2[300]; int r = id - IDM_RCOPY;
        snprintf(l, sizeof l, _("A virtual copy of the card in %s:"), rds[r].name);
        snprintf(l2, sizeof l2, _("%s.%s — name (for this list):"), rds[r].type, rds[r].id);
        in_copy = r; input_box(l, l2, "");
        return;
    }
    if (id == IDM_RMODE || id == IDM_RMODE + 1) {
        int a = id - IDM_RMODE;
        if (rdr_asis == a) return;
        rdr_asis = a; conf_set("reader_mode", a ? "asis" : 0);
        if (card_in && card_rdr >= 0) card_from_reader(card_rdr);   /* again, the other way */
        return;
    }
    if (id >= IDM_CNEW && id < IDM_CNEW + NCTYPES) {
        char l[300]; in_card = id - IDM_CNEW;
        snprintf(l, sizeof l, _("New smart card %s (a random number)."), CTYPES[in_card]);
        input_box(l, _("Name (for this list, e.g. the user):"), "");
        return;
    }
    if (id >= IDM_CDEL && id < IDM_CDEL + 64) { card_delete(id - IDM_CDEL); return; }
    if (id >= IDM_RDRS && id < IDM_RDRS + 8) { card_from_reader(id - IDM_RDRS); return; }
    if (id >= IDM_USB && id < IDM_USB + 32) {     /* waiting for the session's quiet: a click keeps it there */
        int i = id - IDM_USB;
        if (i < nud) usb_cmd("%s %s", uds[i].passed && !uds[i].drain ? "release" : "pass", uds[i].sys);
        return;
    }
    if (id >= IDM_FOLDER && id < IDM_FOLDER + 32) {
        int i = id - IDM_FOLDER; struct ud *u = i < nfo ? folder_ud(i) : 0;
        if (i >= nfo) return;
        if (u && u->passed && !u->drain) usb_cmd("release %s", u->sys);
        else if (folder_ok(i)) dir_pass(fos[i].path);
        else ui_msg(_("%s: no such folder"), folder_show(i));
        return;
    }
    if (id >= IDM_FDEL && id < IDM_FDEL + 32) {
        int i = id - IDM_FDEL; struct ud *u = i < nfo ? folder_ud(i) : 0;
        if (i >= nfo) return;
        if (u && u->passed) usb_cmd("release %s", u->sys);
        ui_msg(_("%s: removed from the list"), folder_show(i));
        memmove(fos + i, fos + i + 1, (nfo - i - 1) * sizeof *fos); nfo--;
        folders_save();
        return;
    }
    if (id >= IDM_RES && id < IDM_RES + NRES) { res_choose(RES[id - IDM_RES][0], RES[id - IDM_RES][1]); return; }
    if (id == IDM_LANG_ENV || id == IDM_LANG_EN || (id >= IDM_LANGS && id < IDM_LANGS + nlng)) {
        snprintf(lang_set, sizeof lang_set, "%s", id == IDM_LANG_ENV ? "" : id == IDM_LANG_EN ? "en" : lngs[id - IDM_LANGS].code);
        conf_set("lang", lang_set[0] ? lang_set : 0);
        lang_apply(); menus_build(); title(); ui_layout();
        return;
    }
    switch (id) {
    case IDM_RECONNECT: memset(conns, 0, sizeof conns); cc = act = 0; connect_7009(); ui_msg("%s", _("Reconnected")); break;
    case IDM_SERVER: input_box(_("Another server…"), _("Address or name (TCP 7009):"), srvname); break;
    case IDM_MACNET:
        if (!sn_auto) break;
        sn_pernet = !sn_pernet; conf_set("pseudo_mac", sn_pernet ? "network" : 0);
        memset(conns, 0, sizeof conns); cc = act = 0; connect_7009();
        ui_msg(sn_pernet ? _("Pseudo-MAC: one per terminal network — %s") : _("Pseudo-MAC: one for this computer — %s"), SN);
        break;
    case IDM_MACTYPE: if (SN[0]) paste_text((const unsigned char *)SN, strlen(SN)); break;
    case IDM_MACCLIP: if (SN[0]) { clip_set(SN, strlen(SN)); ui_msg(_("Pseudo-MAC %s is in the clipboard"), SN); } break;
    case IDM_MIC:
        mic_set(!mic_on); conf_set("mic", mic_on ? 0 : "off");
        ui_msg("%s", mic_on ? _("Microphone: the sound of this computer goes to the session when it records")
                            : _("Microphone: off — the session gets silence"));
        ui_status_redraw(); break;
    case IDM_EXIT: leave(2, 0); break;        /* the drives given back first (srdrv.c) */
    case IDM_DIR: CloseHandle(CreateThread(0, 0, dir_thread, 0, 0, 0)); break;
    case IDM_USB_AUTO: usb_auto = !usb_auto; usb_cmd("auto %d", usb_auto); break;
    case IDM_USB_SINK:
        usb_sink = !usb_sink; usb_cmd("sink %d", usb_sink); conf_set("unplug", usb_sink ? "answer" : "gone");
        ui_msg("%s", usb_sink ? _("A drive pulled out while the session writes: srusb answers for it until the server is quiet")
                              : _("A drive pulled out: gone at once, as from a DTU (the server may hang if it was writing)"));
        break;
    case IDM_USB_ADMIN: usb_admin_set(!usb_admin); break;
    case IDM_PASTE: paste_req = 1; break;
    case IDM_LSYNC: lsync = !lsync; conf_set("layout_sync", lsync ? 0 : "off"); if (lsync) sync_layout(); break;
    case IDM_LFLIP: sgroup = !sgroup; sync_layout(); break;
    case IDM_CARDOUT: card_out(); break;
    case IDM_RDRAUTO: rdr_auto = !rdr_auto; conf_set("reader", rdr_auto ? 0 : "manual"); break;
    case IDM_FULL: ui_fullscreen(!fullscr); break;
    case IDM_CODES: doc_open(dtu_shown); break;
    case IDM_ABOUT:
        snprintf(t, sizeof t, "%s\n\n%s\n\n%s %s", _("Sun Ray DTU emulator (srclient)"),
                 _("A software terminal for Sun Ray Server Software 4.0: screen, keyboard, sound, microphone, cards"),
                 __DATE__, __TIME__);
        modal_enter(); MessageBoxW(hw, wz(t), wz(_("About…")), MB_OK | MB_ICONINFORMATION); modal_exit();
        break;
    }
}
static int in_screen(int x, int y) { return x >= ox && y >= oy && x < ox + W && y < oy + H; }
static LRESULT CALLBACK wproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    static int capt;
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT c; HBRUSH b;
        GetClientRect(h, &c);
        BitBlt(dc, ox, oy, W, H, mdc, 0, 0, SRCCOPY);
        b = GetStockObject(BLACK_BRUSH);
        if (fullscr) {                       /* around the screen */
            RECT r;
            SetRect(&r, 0, 0, c.right, oy); FillRect(dc, &r, b);
            SetRect(&r, 0, oy + H, c.right, c.bottom); FillRect(dc, &r, b);
            SetRect(&r, 0, oy, ox, oy + H); FillRect(dc, &r, b);
            SetRect(&r, ox + W, oy, c.right, oy + H); FillRect(dc, &r, b);
        } else {
            RECT r; SetRect(&r, W, 0, c.right, c.bottom - SH); FillRect(dc, &r, b);
            SetRect(&r, 0, H, W, c.bottom - SH); FillRect(dc, &r, b);
            status_paint(dc);
        }
        EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: if (fullscr) { RECT c; GetClientRect(h, &c); ox = (c.right - W) / 2; oy = (c.bottom - H) / 2; if (ox < 0) ox = 0; if (oy < 0) oy = 0; }
        status_layout(); InvalidateRect(h, 0, FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            POINT p; GetCursorPos(&p); ScreenToClient(h, &p);
            if (in_screen(p.x, p.y) && (scur || scur_hide)) { SetCursor(scur_hide ? 0 : scur); return TRUE; }
        }
        break;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
        win_key(l >> 16 & 0xff, l >> 24 & 1, (int)w, m == WM_KEYDOWN || m == WM_SYSKEYDOWN, m == WM_KEYDOWN || m == WM_SYSKEYDOWN ? (int)(l >> 30 & 1) : 0);
        return 0;                            /* Alt, F10, Alt+F4…: the session's, not the window's */
    case WM_SYSCHAR: case WM_CHAR: return 0;
    case WM_INPUTLANGCHANGE: win_layout_changed((HKL)l); break;
    case WM_KILLFOCUS: if (nkeys || shiftmask) { nkeys = 0; shiftmask = 0; send_kbd(); } break;
    case WM_SETFOCUS: win_layout_changed(GetKeyboardLayout(0)); break;
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(l) - ox, y = (short)HIWORD(l) - oy;
        if (!capt && !in_screen(x + ox, y + oy)) break;
        mx = x < 0 ? 0 : x >= W ? W - 1 : x; my = y < 0 ? 0 : y >= H ? H - 1 : y; send_mouse(); return 0; }
    case WM_LBUTTONDOWN: case WM_MBUTTONDOWN: case WM_RBUTTONDOWN:
    case WM_LBUTTONUP: case WM_MBUTTONUP: case WM_RBUTTONUP: {
        int x = (short)LOWORD(l), y = (short)HIWORD(l), down = m == WM_LBUTTONDOWN || m == WM_MBUTTONDOWN || m == WM_RBUTTONDOWN;
        int bit = m == WM_LBUTTONDOWN || m == WM_LBUTTONUP ? 1 : m == WM_MBUTTONDOWN || m == WM_MBUTTONUP ? 2 : 4, i;
        if (down && !in_screen(x, y)) {      /* the status bar: an item's menu */
            POINT p;
            for (i = 0; i < NH; i++) if (PtInRect(&hr[i], (POINT){x, y})) break;
            if (i == H_CODE) { doc_open(dtu_shown); return 0; }
            if (i < NH && bit == 1) {
                int sub = i == H_SRV || i == H_MIC ? MN_SRV : i == H_RES ? MN_VIEW : i == H_USB ? MN_USB : MN_CARDS;
                p.x = hr[i].left; p.y = hr[i].top; ClientToScreen(h, &p);
                TrackPopupMenu(GetSubMenu(hmenu, sub), TPM_LEFTALIGN | TPM_BOTTOMALIGN, p.x, p.y, 0, h, 0);
            }
            return 0;
        }
        if (!down && !capt) return 0;
        if (down) { if (!capt++) SetCapture(h); } else if (capt && !--capt) ReleaseCapture();
        mx = x - ox < 0 ? 0 : x - ox >= W ? W - 1 : x - ox; my = y - oy < 0 ? 0 : y - oy >= H ? H - 1 : y - oy;
        if (down) buttons |= bit; else buttons &= ~bit;
        send_mouse(); return 0; }
    case WM_CAPTURECHANGED: capt = 0; if (buttons) { buttons = 0; send_mouse(); } break;
    case WM_MOUSEWHEEL: {                    /* c2: 8 — up, 0x10 — down */
        int bit = GET_WHEEL_DELTA_WPARAM(w) > 0 ? 8 : 0x10;
        buttons |= bit; send_mouse(); buttons &= ~bit; send_mouse(); return 0; }
    case WM_INITMENUPOPUP: {
        MENUINFO mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi; mi.fMask = MIM_MENUDATA;
        /* only the menus of the bar: the submenus made in menu_fill (Create a virtual card…) have 0 there too */
        if (GetMenuInfo((HMENU)w, &mi) && mi.dwMenuData < NMN && GetSubMenu(hmenu, (int)mi.dwMenuData) == (HMENU)w)
            menu_fill((HMENU)w, (int)mi.dwMenuData);
        break; }
    case WM_COMMAND: if (!l) command(LOWORD(w)); return 0;
    case WM_MEASUREITEM: if (mhead_measure((MEASUREITEMSTRUCT *)l)) return TRUE; break;
    case WM_DRAWITEM: if (mhead_draw((DRAWITEMSTRUCT *)l)) return TRUE; break;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)l;
        if (n->hwndFrom == htip && n->code == TTN_GETDISPINFOW) {
            NMTTDISPINFOW *d = (NMTTDISPINFOW *)l;
            d->lpszText = tip_text((int)d->hdr.idFrom - 1);
            return 0;
        }
        break; }
    case WM_DIR_PICKED: dir_pass((char *)l); free((char *)l); return 0;
    case WM_ENTERMENULOOP: case WM_ENTERSIZEMOVE: modal_enter(); break;
    case WM_EXITMENULOOP: case WM_EXITSIZEMOVE: modal_exit(); break;
    case WM_TIMER: if (w == 1 && modal) net_once(0); return 0;
    case WM_CLOSE: leave(2, 0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void ui_init(int argc, char **argv)
{
    WNDCLASSW wc; NONCLIENTMETRICSW nm; INITCOMMONCONTROLSEX ic; int i; char v[32];
    (void)argc; (void)argv;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wproc; wc.hInstance = GetModuleHandleW(0); wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hIcon = LoadIconW(GetModuleHandleW(0), MAKEINTRESOURCEW(1)); wc.lpszClassName = L"SrClient";
    RegisterClassW(&wc);
    nm.cbSize = sizeof nm; SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
    ufont = CreateFontIndirectW(&nm.lfMessageFont);
    nm.lfMenuFont.lfHeight = nm.lfMenuFont.lfHeight * 85 / 100; sfont = CreateFontIndirectW(&nm.lfMenuFont);
    {   HDC dc = GetDC(0); SH = MulDiv(26, GetDeviceCaps(dc, LOGPIXELSY), 96); ReleaseDC(0, dc); }
    hw = CreateWindowExW(0, L"SrClient", L"Sun Ray", WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX & ~WS_THICKFRAME,
                         CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, 0, 0, GetModuleHandleW(0), 0);
    menus_build();
    ic.dwSize = sizeof ic; ic.dwICC = ICC_WIN95_CLASSES; InitCommonControlsEx(&ic);
    htip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, 0, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                           CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hw, 0, GetModuleHandleW(0), 0);
    SendMessageW(htip, TTM_SETMAXTIPWIDTH, 0, 600);
    for (i = 0; i < NH; i++) {
        TOOLINFOW ti; memset(&ti, 0, sizeof ti);
        ti.cbSize = TTTOOLINFOW_V2_SIZE;   /* comctl32 v5 (no manifest) refuses the larger one */ ti.uFlags = TTF_SUBCLASS; ti.hwnd = hw; ti.uId = i + 1; ti.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(htip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
    cards_load();
    rdr_auto = !(conf_get("reader", v, sizeof v) && !strcmp(v, "manual"));      /* the keys of srui.c */
    rdr_asis = conf_get("reader_mode", v, sizeof v) && !strcmp(v, "asis");
    ui_layout();
    title();
    ShowWindow(hw, SW_SHOW);
    win_layout_changed(GetKeyboardLayout(0));
}
/* the resolution at start: the saved one, else the largest of RES the work area takes */
static void start_res(int *w, int *h)
{
    char v[32]; int a, b, i; RECT r;
    if (conf_get("resolution", v, sizeof v) && sscanf(v, "%dx%d", &a, &b) == 2 && a >= 640 && b >= 480) { *w = a; *h = b; return; }
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
    for (i = NRES - 1; i >= 0; i--)
        if (RES[i][0] + 16 <= r.right - r.left && RES[i][1] + 100 <= r.bottom - r.top) { *w = RES[i][0]; *h = RES[i][1]; return; }
}

/* one turn of the network: the sockets (waiting at most us), the timers of srclient.c. Also from
   WM_TIMER while Windows runs a loop of its own (a menu open, the window moved, a message box) —
   else the session, srusb and the debug channel would wait for it */
static void net_once(long us)
{
    fd_set rf, wf; struct timeval tv; int r;
    FD_ZERO(&rf); FD_ZERO(&wf); FD_SET(usock, &rf);
    if (tsock >= 0) FD_SET(tsock, tconnecting ? &wf : &rf);
    dbg_fds(&rf);
    if (usb_lsn != INVALID_SOCKET) FD_SET(usb_lsn, &rf);
    if (usb_sk != INVALID_SOCKET) FD_SET(usb_sk, &rf);
    tv.tv_sec = 0; tv.tv_usec = us;
    r = select(0, &rf, &wf, 0, &tv);
    if (r > 0 && tsock >= 0 && tconnecting && FD_ISSET(tsock, &wf)) connect_done();
    if (tsock >= 0 && tconnecting && now() - tconn_t > 10) connect_fail("timed out", 27);
    if (r > 0) dbg_io(&rf);
    if (r > 0 && tsock >= 0 && FD_ISSET(tsock, &rf)) tcp_io();
    if (r > 0 && FD_ISSET(usock, &rf)) udp_io();
    if (r > 0 && usb_lsn != INVALID_SOCKET && FD_ISSET(usb_lsn, &rf)) usb_accept();
    if (r > 0 && usb_sk != INVALID_SOCKET && FD_ISSET(usb_sk, &rf)) usb_read();
    win_mic_poll();
    tick(now());
}
static int win_main(int argc, char **argv)
{
    int c, gset = 0; const char *dpath = 0; char *server = 0, lc[16] = "", v[300]; WSADATA wd;
    {   char *a = getenv("APPDATA");
        snprintf(conf_dir, sizeof conf_dir, "%s\\srclient", a && *a ? a : ".");
        CreateDirectoryA(conf_dir, 0);
    }
    if (!GetStdHandle(STD_ERROR_HANDLE) || GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_UNKNOWN) {
        char p[MAX_PATH + 40]; conf_file(p, sizeof p, "srclient.log");   /* no console: the log */
        freopen(p, "w", stderr);
    }
    setvbuf(stderr, 0, _IONBF, 0);
    SetProcessDPIAware();
    while ((c = getopt(argc, argv, "g:n:c:C:k:eLKD:")) != -1) {
        if (c == 'g') gset = sscanf(optarg, "%dx%d", &W, &H) == 2;
        else if (c == 'D') dpath = optarg;
        else if (c == 'K') kiosk = 1;
        else if (c == 'n') { snprintf(SN, sizeof SN, "%s", optarg); sn_auto = 0; }
        else if ((c == 'c' || c == 'C') && strchr(optarg, '.')) {
            snprintf(CARD, sizeof CARD, "%.*s", (int)(strchr(optarg, '.') - optarg), optarg);
            snprintf(CARDID, sizeof CARDID, "%s", strchr(optarg, '.') + 1);
            card_in = c == 'c';
        }
        else if (c == 'k') kbdlayout = atoi(optarg) & 0xff;
        else if (c == 'e') card_emul = 1;
        else if (c == 'L') lsync = 0;
        else {
            MessageBoxA(0, "srclient [-g WxH] [-n SN] [-c|-C CARDTYPE.ID [-e]] [-k LAYOUT] [-L] [-K] [-D tcp:PORT] [SERVER]", "srclient", MB_OK);
            return 2;
        }
    }
    if (optind < argc) server = argv[optind];
    if (getenv("SR_LAYOUT_WAIT")) lay_wait = atof(getenv("SR_LAYOUT_WAIT"));
    gettimeofday(&t0, 0);
    WSAStartup(MAKEWORD(2, 2), &wd);
    {   LANGID l = GetUserDefaultUILanguage();   /* the language of the window: of Windows, or lang= */
        snprintf(lc, sizeof lc, "%s", PRIMARYLANGID(l) == LANG_RUSSIAN ? "ru" : "en");
        snprintf(lang_env, sizeof lang_env, "%s", lc);
    }
    lang_scan(argv[0]);
    conf_get("lang", lang_set, sizeof lang_set);
    lang_apply();
    sn_pernet = conf_get("pseudo_mac", v, sizeof v) && !strcmp(v, "network");
    mic_on = !(conf_get("mic", v, sizeof v) && !strcmp(v, "off"));
    if (conf_get("layout_sync", v, sizeof v) && !strcmp(v, "off")) lsync = 0;
    usb_sink = conf_get("unplug", v, sizeof v) && !strcmp(v, "answer");
    usb_admin = conf_get("usb_admin", v, sizeof v) && !strcmp(v, "1");
    folders_load();
    if (kiosk && !gset) { W = GetSystemMetrics(SM_CXSCREEN); H = GetSystemMetrics(SM_CYSCREEN); }
    else if (!gset) start_res(&W, &H);
    screen_alloc();
    ui_init(argc, argv);
    if (kiosk) ui_fullscreen(1);
    win_audio_open();
    if (!server && conf_get("server", v, sizeof v) && v[0]) server = strdup(v);
    if (!server) {                            /* no server yet: ask */
        MSG ms;
        input_box(_("Sun Ray server"), _("Address or name (TCP 7009):"), "");
        while (!server_set && !quit && GetMessageW(&ms, 0, 0, 0) > 0) {
            if (hin && IsDialogMessageW(hin, &ms)) continue;
            TranslateMessage(&ms); DispatchMessageW(&ms);
        }
        if (!server_set) return 0;
        server = strdup(server_in); conf_set("server", server); server_set = 0;
    }
    net_start(server);
    if (sn_busy) ui_warn(_("Terminal with pseudo-MAC %s is running already on this computer (another window): not connecting"), SN);
    title();
    ui_status_redraw();
    if (dpath) dbg_open(dpath);
    while (!quit) {
        MSG ms;
        net_once(pqi < pqn || ndq || mic_live ? 4000 : 10000);
        while (PeekMessageW(&ms, 0, 0, 0, PM_REMOVE)) {
            if (ms.message == WM_QUIT) quit = 1;
            if (hin && IsDialogMessageW(hin, &ms)) continue;
            TranslateMessage(&ms); DispatchMessageW(&ms);
        }
        if (server_set) { server_set = 0; leave(1, server_in); }   /* the drives given back first */
    }
    if (card_in) card(0);                     /* as a DTU switched off: the card out */
    usb_stop();
    return 0;
}
int WINAPI WinMain(HINSTANCE i, HINSTANCE p, LPSTR c, int s)
{
    (void)i; (void)p; (void)c; (void)s;
    return win_main(__argc, __argv);
}
