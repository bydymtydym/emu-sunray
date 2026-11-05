/*
 * srusbw.c — srusb on Windows (included by srusb.c instead of its usbfs part): the USB drives of
 * this host — disks and CD/DVD drives whose device has a USB parent (USBSTOR, UAS), found through
 * SetupAPI — passed whole: their volumes are locked and dismounted on this host while passed, the
 * server's SCSI commands (Bulk-Only Transport, as from a DTU port) go to the drive as they are
 * (IOCTL_SCSI_PASS_THROUGH_DIRECT on \\.\PhysicalDriveN, \\.\CdRomN). That needs the rights of an
 * administrator: without them "note needadmin" (the window offers to start srusb elevated). The
 * disk with Windows on it is never listed. VID:PID and the serial number — of the USB device (its
 * instance ID USB\VID_xxxx&PID_yyyy\SERIAL; one made up by Windows, with '&', is no serial).
 * The window talks to srusb over a TCP connection to 127.0.0.1 (-C PORT) instead of stdin/stdout.
 * No RS-232: srser.c is not built, its calls are empty here.
 */
#include <setupapi.h>
#include <cfgmgr32.h>
#include <ntddscsi.h>

static const GUID G_DISK = { 0x53f56307, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
static const GUID G_CDROM = { 0x53f56308, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
#define WD_MAXIO (1 << 20)               /* the largest data phase of one command */
#define WD_TMO 30                        /* s: a CD drive spins up */
static double dnow(void);                /* vdisk.c, srusb.c */
static void w16(unsigned char *p, unsigned v);
static void w32(unsigned char *p, unsigned long v);
static unsigned long le32(const unsigned char *p);
static void dev_unplugged(struct dev *d);

/* ---------- the drives of this host ---------- */
struct wd {                              /* a drive passed: its handles, Bulk-Only Transport */
    HANDLE h, vol[16]; int nvol, gone;
    int st, stall; unsigned tag, dlen, residue, blen, bpos; unsigned char status, in, cdb[16], cdblen;
    unsigned char *buf, sense[18]; int sense_ok;
};
static int sys_disk = -1;                /* the disk with Windows on it */

static unsigned long long wfnv(const wchar_t *s)
{
    unsigned long long h = 14695981039346656037ULL;
    for (; *s; s++) { h ^= towlower(*s); h *= 1099511628211ULL; }
    return h;
}
static void trim(char *s) { int n = strlen(s); while (n && s[n - 1] == ' ') s[--n] = 0; while (*s == ' ') memmove(s, s + 1, n--); }
/* type and number of a disk or CD/DVD drive (or of a volume: its disk's), -1 — none */
static int dev_number(HANDLE h, int *type)
{
    STORAGE_DEVICE_NUMBER n; DWORD r;
    if (type) *type = -1;
    if (!DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, 0, 0, &n, sizeof n, &r, 0)) return -1;
    if (type) *type = n.DeviceType;
    return n.DeviceNumber;
}
/* the USB device above devinst: VID:PID, the serial number (from the instance ID); 0 — not USB */
static int usb_parent(DEVINST di, char *vp, int vsz, char *ser, int ssz)
{
    wchar_t id[400]; DEVINST p = di; int up;
    for (up = 0; up < 8; up++) {
        if (CM_Get_Parent(&p, p, 0) != CR_SUCCESS || CM_Get_Device_IDW(p, id, 400, 0) != CR_SUCCESS) return 0;
        if (!wcsncmp(id, L"USB\\VID_", 8) && wcslen(id) >= 21) {
            wchar_t *s = wcsrchr(id, '\\');
            if (wcsstr(id, L"&MI_")) continue;                  /* an interface of a composite device: its parent */
            snprintf(vp, vsz, "%.4ls:%.4ls", id + 8, id + 17);
            { char *c; for (c = vp; *c; c++) *c = tolower((unsigned char)*c); }
            if (s && !wcschr(s, '&')) { w_utf8(s + 1, ser, ssz); tok(ser); } else ser[0] = 0;
            return 1;
        }
    }
    return 0;
}
/* the volumes on the drive of type/number: each handle (0 access: query; else locked) */
static int volumes_of(int type, int num, int access, HANDLE *hv, int max, char *labels, int lsz)
{
    wchar_t vn[MAX_PATH], lab[MAX_PATH + 1]; HANDLE f = FindFirstVolumeW(vn, MAX_PATH); int n = 0;
    if (labels) labels[0] = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    do {
        int l = wcslen(vn), t = -1, k; HANDLE h;
        if (l && vn[l - 1] == '\\') vn[l - 1] = 0;
        h = CreateFileW(vn, access, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
        if (l) vn[l - 1] = '\\';
        if (h == INVALID_HANDLE_VALUE) continue;
        if ((k = dev_number(h, &t)) != num || t != type) { CloseHandle(h); continue; }
        if (labels && GetVolumeInformationW(vn, lab, MAX_PATH + 1, 0, 0, 0, 0, 0) && lab[0] && !labels[0]) w_utf8(lab, labels, lsz);
        if (hv && n < max) hv[n++] = h; else { CloseHandle(h); n++; }
    } while (FindNextVolumeW(f, vn, MAX_PATH));
    FindVolumeClose(f);
    return n;
}
/* the drive letters of a volume, "D:" */
static void vol_letters(HANDLE h, char *o, int sz)
{
    wchar_t vn[MAX_PATH], v[MAX_PATH]; HANDLE f = FindFirstVolumeW(vn, MAX_PATH); int t0 = -1, n0 = dev_number(h, &t0);
    o[0] = 0;
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        int l = wcslen(vn), t = -1; HANDLE q; DWORD r;
        vn[l - 1] = 0; q = CreateFileW(vn, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0); vn[l - 1] = '\\';
        if (q == INVALID_HANDLE_VALUE) continue;
        if (dev_number(q, &t) == n0 && t == t0 && GetVolumePathNamesForVolumeNameW(vn, v, MAX_PATH, &r) && v[0]) {
            char s[16]; int l0 = strlen(o); w_utf8(v, s, sizeof s);
            if (l0 + 4 < sz) snprintf(o + l0, sz - l0, "%s%.2s", l0 ? " " : "", s);
        }
        CloseHandle(q);
    } while (FindNextVolumeW(f, vn, MAX_PATH));
    FindVolumeClose(f);
}

struct hd {
    char sys[64], vp[16], serial[128], name[160];
    int storage, st, first, cd, num;     /* st: 1 host, 2 passed; num: \\.\PhysicalDriveN, \\.\CdRomN */
    time_t t; unsigned long long size; char vend[40], prod[40];
};
static struct hd hds[64]; static int nhd, autop = 1, ctl;
static int sinkp;
static SOCKET ctl_fd = INVALID_SOCKET;   /* -C PORT: the window */

static void event(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void event(const char *f, ...)
{
    va_list ap; char l[1200]; int n;
    if (!ctl || ctl_fd == INVALID_SOCKET) return;
    va_start(ap, f); n = vsnprintf(l, sizeof l - 1, f, ap); va_end(ap);
    if (n > (int)sizeof l - 2) n = sizeof l - 2;
    l[n++] = '\n';
    send(ctl_fd, l, n, 0);
}
/* ---------- RS-232: none ---------- */
static int ser_cl = -1, ser_fd = -1, ser_rd, ser_qn, ser_na; static char *ser_dev, ser_link[1];
#define SER_VIRT 0
static void ser_announce(void) {}
static void ser_allocate(const char *l) { (void)l; }
static void ser_switch(const char *spec) { event("note sernodev\t%s\t%s", spec, "no RS-232 on Windows"); }
static void ser_message(struct cl *c, unsigned char *m, int n) { (void)c; (void)m; (void)n; }
static void ser_closed(void) {}
static void ser_init(void) {}
static void ser_tick(void) {}
static void ser_input(void) {}
static void ser_flush_out(void) {}

static void hd_event(struct hd *h)
{
    event("dev %s %s %s %s %s %llu %s", h->sys, h->st == 2 ? "passed" : "host", h->cd ? "cd" : "disk", h->vp,
          h->serial[0] ? h->serial : "-", h->size, h->name);
}
static struct hd *hd_find(const char *sys)
{
    int i;
    for (i = 0; i < nhd; i++) if (!strcmp(hds[i].sys, sys)) return &hds[i];
    return 0;
}
static void wd_free(struct dev *d)
{
    struct wd *w = d->w; DWORD r;
    if (!w) return;
    while (w->nvol > 0) {
        HANDLE v = w->vol[--w->nvol];
        DeviceIoControl(v, FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &r, 0); CloseHandle(v);
    }
    if (w->h != INVALID_HANDLE_VALUE) {
        DeviceIoControl(w->h, IOCTL_DISK_UPDATE_PROPERTIES, 0, 0, 0, 0, &r, 0);   /* the partitions anew */
        CloseHandle(w->h);
    }
    if (w->buf) VirtualFree(w->buf, 0, MEM_RELEASE);
    free(w); d->w = 0;
}
static void dev_free_host(struct dev *d)   /* the device (the folder) back to this host */
{
    if (d->v) { vd_free(d->v); d->v = 0; return; }
    wd_free(d);
}
static void dev_release(struct dev *d) { dev_free_host(d); d->used = 0; }
static void dev_gone(struct dev *d, const char *why)
{
    logm("%s: %s (addr 1.1.2.%d)", d->sys, why, d->n);
    unannounce(d);
    dev_release(d);
}

/* pass: the drive opened for SCSI pass-through, its volumes locked and dismounted */
static int dev_add(struct hd *h)
{
    struct dev *d = 0; struct wd *w; wchar_t p[40]; int i, k; DWORD r;
    unsigned char dd[18] = { 18, 1, 0x00, 0x02, 0, 0, 0, 64, 0, 0, 0, 0, 0x00, 0x01, 1, 2, 3, 1 };
    unsigned char cd[32] = { 9, 2, 32, 0, 1, 1, 0, 0x80, 50,  9, 4, 0, 0, 2, 8, 6, 0x50, 0,
                             7, 5, 0x81, 2, 64, 0, 0,  7, 5, 0x02, 2, 64, 0, 0 };
    unsigned v = 0, pp = 0;
    for (i = 0; i < NDEV; i++) if (!devs[i].used) { d = &devs[i]; break; }
    if (!d) { logm("%s: too many devices", h->sys); return -1; }
    w = calloc(1, sizeof *w);
    swprintf(p, 40, h->cd ? L"\\\\.\\CdRom%d" : L"\\\\.\\PhysicalDrive%d", h->num);
    w->h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (w->h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        logm("%s: %ls: error %lu%s", h->sys, p, e, e == ERROR_ACCESS_DENIED ? " (needs the rights of an administrator)" : "");
        if (e == ERROR_ACCESS_DENIED) event("note needadmin\t%s\t%s", h->name, h->sys);
        else event("note nodev\t%ls\terror %lu", p, e);
        free(w); return -1;
    }
    w->nvol = volumes_of(h->cd ? FILE_DEVICE_CD_ROM : FILE_DEVICE_DISK, h->num, GENERIC_READ | GENERIC_WRITE, w->vol, 16, 0, 0);
    if (w->nvol > 16) w->nvol = 16;
    for (k = 0; k < w->nvol; k++)
        if (!DeviceIoControl(w->vol[k], FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &r, 0)) {
            char lt[40]; vol_letters(w->vol[k], lt, sizeof lt);
            logm("%s: volume %s is in use on this host (files open): not passed", h->sys, lt[0] ? lt : "?");
            event("note hostbusy\t%s\t%s\t%s", h->name, lt[0] ? lt : "?", "files open");
            while (k-- > 0) DeviceIoControl(w->vol[k], FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &r, 0);
            while (w->nvol > 0) CloseHandle(w->vol[--w->nvol]);
            CloseHandle(w->h); free(w); return -1;
        }
    for (k = 0; k < w->nvol; k++) DeviceIoControl(w->vol[k], FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &r, 0);
    if (!(w->buf = VirtualAlloc(0, WD_MAXIO, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) { d->w = w; wd_free(d); return -1; }
    sscanf(h->vp, "%x:%x", &v, &pp);
    dd[8] = v; dd[9] = v >> 8; dd[10] = pp; dd[11] = pp >> 8;
    if (!h->serial[0]) dd[16] = 0;
    memset(d, 0, sizeof *d);
    d->w = w; d->fd = -1; d->conf = 1; d->nif = 1; d->ifno[0] = 0; d->cl = -1;
    memcpy(d->dd, dd, 18); memcpy(d->cd, cd, 32); d->cdlen = 32;
    snprintf(d->sys, sizeof d->sys, "%s", h->sys);
    snprintf(d->manuf, sizeof d->manuf, "%s", h->vend[0] ? h->vend : "USB"); tok(d->manuf);
    snprintf(d->prod, sizeof d->prod, "%s", h->prod[0] ? h->prod : "Drive"); tok(d->prod);
    snprintf(d->serial, sizeof d->serial, "%s", h->serial);
    for (k = 8; k < 128 && dev_by_n(k); k++) ;
    d->n = k; d->devid = devid++; d->used = 1;
    logm("%s: %s %s %s serial %s, %d volume(s) locked -> terminal %s (addr 1.1.2.%d)", h->sys, h->vp, d->manuf, d->prod,
         d->serial[0] ? d->serial : "-", w->nvol, SN, d->n);
    announce(d);
    return 0;
}
static void hd_pass(struct hd *h)
{
    if (h->st == 2) return;
    if (dev_add(h) == 0) { h->st = 2; hd_event(h); }
}
static void hd_release(struct hd *h, const char *why)
{
    int j;
    for (j = 0; j < NDEV; j++) if (devs[j].used && !strcmp(devs[j].sys, h->sys)) dev_gone(&devs[j], why);
    if (h->st == 2) h->st = 1;
}
static int matches(struct hd *h)
{
    int i;
    if (!nspec) return 1;
    for (i = 0; i < nspec; i++)
        if (!strcasecmp(spec[i], h->vp) || !strcmp(spec[i], h->serial) || !strcmp(spec[i], h->sys)) return 1;
    return 0;
}

/* the USB disks and CD/DVD drives now: hds (new ones: listed, passed if asked), gone ones */
static void scan_list(int first, int print)
{
    static double last; char present[64][64]; int np = 0, i, j, g; time_t t = time(0);
    if (!print && dnow() - last < 1) return;
    last = dnow();
    if (sys_disk < 0) {                                  /* the disk of %SystemDrive% */
        wchar_t s[16] = L"\\\\.\\C:"; const char *e = getenv("SystemDrive"); HANDLE q;
        if (e && e[0] && e[1] == ':') s[4] = e[0];
        q = CreateFileW(s, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
        if (q != INVALID_HANDLE_VALUE) { sys_disk = dev_number(q, 0); CloseHandle(q); }
        if (sys_disk < 0) sys_disk = 0;
    }
    for (g = 0; g < 2; g++) {
        HDEVINFO di = SetupDiGetClassDevsW(g ? &G_CDROM : &G_DISK, 0, 0, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        SP_DEVICE_INTERFACE_DATA ifd; int k;
        if (di == INVALID_HANDLE_VALUE) continue;
        ifd.cbSize = sizeof ifd;
        for (k = 0; SetupDiEnumDeviceInterfaces(di, 0, g ? &G_CDROM : &G_DISK, k, &ifd); k++) {
            union { SP_DEVICE_INTERFACE_DETAIL_DATA_W d; char b[2048]; } det; SP_DEVINFO_DATA dv;
            char sys[64], vp[16], ser[128]; HANDLE q; int num, type; struct hd *h;
            det.d.cbSize = sizeof det.d; dv.cbSize = sizeof dv;
            if (!SetupDiGetDeviceInterfaceDetailW(di, &ifd, &det.d, sizeof det, 0, &dv)) continue;
            if (!usb_parent(dv.DevInst, vp, sizeof vp, ser, sizeof ser)) continue;
            snprintf(sys, sizeof sys, "%s%08x", g ? "cd" : "disk", (unsigned)wfnv(det.d.DevicePath));
            q = CreateFileW(det.d.DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
            if (q == INVALID_HANDLE_VALUE) continue;
            num = dev_number(q, &type);
            if (num < 0 || (!g && num == sys_disk)) { CloseHandle(q); continue; }
            if (np < 64) snprintf(present[np++], 64, "%s", sys);
            if ((h = hd_find(sys)) || nhd >= 64) {
                if (h) h->num = num;                         /* renumbered: the same device */
                CloseHandle(q); continue;
            }
            h = &hds[nhd++]; memset(h, 0, sizeof *h);
            snprintf(h->sys, sizeof h->sys, "%s", sys); snprintf(h->vp, sizeof h->vp, "%s", vp);
            snprintf(h->serial, sizeof h->serial, "%s", ser);
            h->cd = g; h->num = num; h->t = t; h->first = first; h->storage = 1;
            {   STORAGE_PROPERTY_QUERY pq; union { STORAGE_DEVICE_DESCRIPTOR s; char b[1024]; } sd; DWORD r;
                DISK_GEOMETRY_EX ge;
                memset(&pq, 0, sizeof pq); pq.PropertyId = StorageDeviceProperty; pq.QueryType = PropertyStandardQuery;
                if (DeviceIoControl(q, IOCTL_STORAGE_QUERY_PROPERTY, &pq, sizeof pq, &sd, sizeof sd, &r, 0)) {
                    if (sd.s.VendorIdOffset && sd.s.VendorIdOffset < r) { snprintf(h->vend, sizeof h->vend, "%s", sd.b + sd.s.VendorIdOffset); trim(h->vend); }
                    if (sd.s.ProductIdOffset && sd.s.ProductIdOffset < r) { snprintf(h->prod, sizeof h->prod, "%s", sd.b + sd.s.ProductIdOffset); trim(h->prod); }
                }
                if (DeviceIoControl(q, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, 0, 0, &ge, sizeof ge, &r, 0))
                    h->size = ge.DiskSize.QuadPart;
            }
            CloseHandle(q);
            volumes_of(g ? FILE_DEVICE_CD_ROM : FILE_DEVICE_DISK, num, 0, 0, 0, h->name, sizeof h->name);
            if (!h->name[0]) snprintf(h->name, sizeof h->name, "%s%s%s", h->vend, h->vend[0] && h->prod[0] ? " " : "", h->prod);
            if (!h->name[0]) snprintf(h->name, sizeof h->name, "%s", vp);
            tok(h->name);
            if (print) continue;
            h->st = 1; hd_event(h);
            if (!matches(h)) continue;
            if (h->first ? all || nspec : autop) hd_pass(h);
            else if (h->first) logm("%s: present at start, not passed (-a, -d)", h->sys);
        }
        SetupDiDestroyDeviceInfoList(di);
    }
    if (print) return;
    for (i = 0; i < nhd; i++) {
        struct hd *h = &hds[i];
        for (j = 0; j < np && strcmp(h->sys, present[j]); j++) ;
        if (j < np) continue;
        for (j = 0; j < NDEV; j++)                           /* unplugged */
            if (devs[j].used && !devs[j].v && !strcmp(devs[j].sys, h->sys)) {
                if (sinkp) dev_unplugged(&devs[j]);
                else dev_gone(&devs[j], "unplugged");
            }
        event("del %s", h->sys);
        hds[i--] = hds[--nhd];
    }
}
static void scan(int first) { scan_list(first, 0); }
static void list(void)
{
    int i;
    scan_list(1, 1);
    for (i = 0; i < nhd; i++)
        printf("%-14s %s  %s %s  serial %s  %llu bytes  %s%s\n", hds[i].sys, hds[i].vp, hds[i].vend, hds[i].prod,
               hds[i].serial[0] ? hds[i].serial : "-", hds[i].size, hds[i].name, hds[i].cd ? "  (CD/DVD)" : "");
}

/* ---------- SCSI pass-through over Bulk-Only Transport ---------- */
static void wd_sense(struct wd *w, int sk, int asc, int ascq)
{
    memset(w->sense, 0, 18); w->sense[0] = 0x70; w->sense[2] = sk; w->sense[7] = 10; w->sense[12] = asc; w->sense[13] = ascq;
    w->sense_ok = 1; w->status = 1;
}
/* the command of the CBW on the drive: data in -> buf (blen), data out — buf[0..dlen) */
static void wd_exec(struct wd *w)
{
    struct { SCSI_PASS_THROUGH_DIRECT s; ULONG pad; UCHAR sense[32]; } x; DWORD r; unsigned n;
    memset(&x, 0, sizeof x);
    x.s.Length = sizeof x.s; x.s.CdbLength = w->cdblen; memcpy(x.s.Cdb, w->cdb, w->cdblen);
    x.s.DataIn = !w->dlen ? SCSI_IOCTL_DATA_UNSPECIFIED : w->in ? SCSI_IOCTL_DATA_IN : SCSI_IOCTL_DATA_OUT;
    x.s.DataTransferLength = w->dlen; x.s.DataBuffer = w->dlen ? w->buf : 0; x.s.TimeOutValue = WD_TMO;
    x.s.SenseInfoOffset = offsetof(__typeof__(x), sense); x.s.SenseInfoLength = sizeof x.sense;
    w->status = 0; w->blen = 0; w->residue = w->dlen;
    if (!DeviceIoControl(w->h, IOCTL_SCSI_PASS_THROUGH_DIRECT, &x, sizeof x, &x, sizeof x, &r, 0)) {
        DWORD e = GetLastError();
        if (e == ERROR_NO_SUCH_DEVICE || e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_FILE_NOT_FOUND ||
            e == ERROR_INVALID_HANDLE || e == ERROR_DEVICE_REMOVED) w->gone = 1;
        logm("SCSI %02x: pass-through error %lu", w->cdb[0], e);
        wd_sense(w, 4, 0x44, 0);                         /* HARDWARE ERROR, INTERNAL TARGET FAILURE */
        return;
    }
    n = x.s.DataTransferLength <= w->dlen ? x.s.DataTransferLength : w->dlen;
    if (w->in) w->blen = n;
    w->residue = w->dlen - n;
    if (x.s.ScsiStatus == 2) {                           /* CHECK CONDITION: the sense, for REQUEST SENSE */
        memset(w->sense, 0, 18); memcpy(w->sense, x.sense, x.s.SenseInfoLength < 18 ? x.s.SenseInfoLength : 18);
        w->sense_ok = 1; w->status = 1;
        logm("SCSI %02x: CHECK CONDITION %x/%02x/%02x", w->cdb[0], w->sense[2] & 15, w->sense[12], w->sense[13]);
    } else if (x.s.ScsiStatus) { w->status = 1; logm("SCSI %02x: status %02x", w->cdb[0], x.s.ScsiStatus); }
    if (verbose) logm("SCSI %02x %s %u -> %u, status %u", w->cdb[0], w->in ? "in" : "out", w->dlen, n, w->status);
}
static void wd_cbw(struct wd *w, const unsigned char *c)
{
    w->tag = le32(c + 4); w->dlen = le32(c + 8); w->in = (c[12] & 0x80) != 0;
    w->cdblen = c[14] & 0x1f; if (w->cdblen > 16) w->cdblen = 16;
    memcpy(w->cdb, c + 15, w->cdblen);
    w->blen = w->bpos = 0; w->status = 0; w->residue = w->dlen;
    if (w->dlen > WD_MAXIO) {                            /* more than the buffer: failed, no data */
        logm("SCSI %02x: %u bytes, more than %d", w->cdb[0], w->dlen, WD_MAXIO);
        w->status = 1; w->st = w->in ? 1 : 2; return;
    }
    if (w->cdb[0] == 0x03 && w->sense_ok) {              /* REQUEST SENSE: the device gave it with the error */
        unsigned n = w->cdb[4] < 18 ? w->cdb[4] : 18;
        if (n > w->dlen) n = w->dlen;
        memcpy(w->buf, w->sense, n); w->blen = n; w->residue = w->dlen - n; w->sense_ok = 0;
        w->st = w->dlen && w->in ? 1 : 3; return;
    }
    if (w->cdb[0] != 0x03) w->sense_ok = 0;
    if (w->dlen && !w->in) { w->st = 2; return; }        /* data out: when it has come */
    wd_exec(w);
    w->st = w->dlen && w->in ? 1 : 3;
}
static unsigned long wd_bulk_out(struct wd *w, const unsigned char *d, unsigned n)
{
    if (w->gone) return E_GONE;
    if (w->st == 0) {
        if (n != 31 || le32(d) != 0x43425355) return E_STALL;
        wd_cbw(w, d);
        return n;
    }
    if (w->st != 2) return E_STALL;
    if (w->dlen <= WD_MAXIO) { unsigned k = n; if (w->bpos + k > w->dlen) k = w->dlen - w->bpos; memcpy(w->buf + w->bpos, d, k); }
    w->bpos += n;
    if (w->bpos >= w->dlen) {
        if (w->dlen <= WD_MAXIO) wd_exec(w); else w->residue = w->dlen;
        w->st = 3;
    }
    return n;
}
static unsigned long wd_bulk_in(struct wd *w, unsigned char *o, unsigned len, int *dl)
{
    if (w->gone) return E_GONE;
    if (w->stall) { w->stall = 0; return E_STALL; }
    if (w->st == 1) {
        unsigned k = w->blen - w->bpos;
        if (!w->blen) { w->st = 3; w->residue = w->dlen; return E_STALL; }     /* no data: the host reads the CSW */
        if (k > len) k = len;
        memcpy(o, w->buf + w->bpos, k); w->bpos += k; *dl = k;
        if (w->bpos >= w->blen) {
            w->st = 3; w->residue = w->dlen - w->blen;
            if (w->residue && k == len) w->stall = 1;    /* a full packet: the host waits for more */
        }
        return k;
    }
    if (w->st == 3) {
        w32(o, 0x53425355); w32(o + 4, w->tag); w32(o + 8, w->residue); o[12] = w->status;
        w->st = 0; *dl = 13;
        return 13;
    }
    return E_STALL;
}
static unsigned long wd_control(struct dev *d, const unsigned char *s, unsigned char *o, int *dl)
{
    unsigned rt = s[0], rq = s[1], wv = le16(s + 2), wl = le16(s + 6), n = 0;
    if (rt == 0x80 && rq == 6) {                         /* GET_DESCRIPTOR */
        int t = wv >> 8, i = wv & 0xff;
        if (t == 1) { memcpy(o, d->dd, 18); n = 18; }
        else if (t == 2) { memcpy(o, d->cd, d->cdlen); n = d->cdlen; }
        else if (t == 3) {
            const char *str = i == 1 ? d->manuf : i == 2 ? d->prod : i == 3 && d->serial[0] ? d->serial : 0; int k;
            if (i == 0) { o[0] = 4; o[1] = 3; o[2] = 0x09; o[3] = 0x04; n = 4; }
            else if (!str) return E_STALL;
            else { for (k = 0; str[k] && k < 126; k++) w16(o + 2 + 2 * k, (unsigned char)str[k]); o[0] = n = 2 + 2 * k; o[1] = 3; }
        } else return E_STALL;
    } else if (rt == 0x80 && rq == 0) { o[0] = o[1] = 0; n = 2; }            /* GET_STATUS */
    else if (rt == 0x80 && rq == 8) { o[0] = d->conf; n = 1; }               /* GET_CONFIGURATION */
    else if (rt == 0 && rq == 9) { d->conf = wv; if (d->owner[0]) dev_owner_line(d, "0"); }
    else if ((rt == 1 && rq == 11) || (rt == 2 && rq == 1) || (rt == 0 && rq == 3)) {
        if (rt == 2) d->w->stall = 0;                    /* CLEAR_FEATURE(HALT) */
    }
    else if (rt == 0xa1 && rq == 0xfe) { o[0] = 0; n = 1; }                   /* GET MAX LUN */
    else if (rt == 0x21 && rq == 0xff) { d->w->st = 0; d->w->stall = 0; }    /* Bulk-Only reset */
    else return E_STALL;
    if (n > wl) n = wl;
    *dl = n;
    return n;
}

/* the window: a TCP connection to 127.0.0.1:PORT (-C) — its commands in, the events out */
static int ctl_connect(int port)
{
    struct sockaddr_in a; int one = 1;
    if ((ctl_fd = socket(AF_INET, SOCK_STREAM, 0)) == INVALID_SOCKET) return -1;
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(ctl_fd, (struct sockaddr *)&a, sizeof a) < 0) { closesocket(ctl_fd); ctl_fd = INVALID_SOCKET; return -1; }
    setsockopt(ctl_fd, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
    return 0;
}
