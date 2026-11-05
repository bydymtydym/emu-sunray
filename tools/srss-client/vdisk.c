/*
 * vdisk.c — a folder of this host as a USB flash drive of the terminal (included by srusb.c).
 * The drive is made on the fly, as QEMU vvfat does:
 *   - an MBR with one FAT32 partition (from sector 2048);
 *   - the boot sector, the FATs and the directories are made from the folder tree, the file data
 *     is read from the files themselves;
 *   - what the server writes goes to an overlay (a sparse temporary file, cluster by cluster, copy
 *     on write);
 *   - when the writes stop for VD_QUIET s (or on SYNCHRONIZE CACHE, release, exit) the volume is
 *     parsed and the changes are applied to the folder: new, changed, renamed and moved, deleted
 *     files and directories. The files of the folder are then the data of the volume again.
 * The server does not re-read a mounted pcfs: the FAT is read at mount, a directory at its first
 * use, then nothing is read again, and UNIT ATTENTION reaches nobody (no commands come). So when
 * the folder changes on this host, the drive is "unplugged" and plugged in again, made anew (after
 * VD_SETTLE s without writes of the server); made anew in place, the server's FAT and ours differ
 * and its writes fail (I/O error) or would spoil files (experiments: docs/srss-client/notes.md).
 * USB: Bulk-Only Transport, SCSI (INQUIRY, READ CAPACITY, READ/WRITE(6/10) ...).
 * The serial number is made from HOSTNAME:/real/path of the folder: rules of the server (usb-storage.tsv)
 * can name it; the same path on another host is another drive.
 * Not in the volume: symbolic links to directories, special files, files of 4 GiB and more, names
 * FAT cannot hold (\ / : * ? " < > |, a trailing dot or space), what this host cannot read, a name
 * equal to an earlier one of its directory but for the case.
 */
#ifndef _WIN32                           /* Windows: srusbw.h */
#include <sys/stat.h>
#include <sys/time.h>
#include <limits.h>
#include <linux/falloc.h>
#include <sys/file.h>
#endif

#define VD_SEC 512
#define VD_PART 2048ULL                  /* the partition starts here */
#define VD_FREE (1ULL << 30)             /* free space of the volume */
#define VD_QUIET 2.0                     /* s without writes: apply them to the folder */
#define VD_SETTLE 5.0                    /* s without writes: the folder may be re-read */
#define VD_GONE 30.0                     /* s the session's changes wait for a folder gone away */
#define VD_HMAX 60.0                     /* s of changes on this host without a pause: plugged in anew anyway */
#define VD_MAXN 100000                   /* files and directories */
#define VD_MAXIO (1 << 20)               /* the largest READ/WRITE, bytes */

enum { VC_ZERO, VC_FILE, VC_OVL };
struct vcl { unsigned char kind; int node; unsigned idx; };   /* VC_FILE: idx-th cluster of node */
struct vn {                              /* a file or directory of the volume */
    char *name;                          /* the long name = the name on this host (UTF-8) */
    int parent, dir;                     /* parent: index, -1 for the root (node 0) */
    unsigned long long size;
    unsigned first, fdt;                 /* first cluster (0: an empty file), FAT date << 16 | time */
    int match, tmp; char *cur;           /* vd_sync */
    long long hsz, hmt, hino;            /* the file on this host as the volume took it: changed since -
                                            the session's version does not overwrite it */
};
struct vdisk {
    char path[PATH_MAX], label[12], serial[24];
    unsigned spc, cs, rsv, fatsz, ncl, volid;   /* sectors per cluster, bytes per cluster, reserved
                                                   sectors, sectors per FAT, clusters */
    unsigned long long vsec, nsec, data0;       /* volume sectors, disk sectors, the first data sector */
    unsigned char *meta;                 /* volume sectors 0 .. data0 - 1: boot, FSInfo, FATs */
    struct vcl *cm;                      /* cluster c (2 .. ncl + 1): cm[c] */
    int ofd;                             /* the overlay: cluster c at (c - 2) * cs */
    struct vn *nd; int nn, ncap, skipped;
    int fdn, fd;                         /* the open file of node fdn */
    double lastw, lastscan; int dirty, syncnow, waiting;     /* waiting: plugged in, the server not yet here */
    double gone_t;                       /* the folder missing when its changes were to be applied: since */
    double werr_t;                       /* the last "no room for the session's writes" note */
    unsigned long long sig;              /* the folder tree as it was seen */
    unsigned long long hsig; double hchg_t;  /* changed on this host: the last scan, since (0 — no change) */
    int lk[64], nlk;                     /* flock: the folder exclusive, the folders above it shared */
    /* Bulk-Only Transport: st 0 command, 1 data in, 2 data out, 3 status */
    int st, stall; unsigned tag, dlen, residue; unsigned char status, sk, asc, ascq, op;
    unsigned char *buf; unsigned bcap, blen, bpos; unsigned long long lba; unsigned cnt;
};

static double dnow(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec + t.tv_usec / 1e6; }
static void w16(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void w32(unsigned char *p, unsigned long v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static unsigned long le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned long)p[3] << 24; }
static unsigned long be32(const unsigned char *p) { return (unsigned long)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static unsigned long long fnv(const void *d, size_t n, unsigned long long h)
{
    const unsigned char *p = d;
    while (n--) { h ^= *p++; h *= 1099511628211ULL; }
    return h;
}

/* ---------- names ---------- */
/* UTF-8 -> UTF-16 (at most max units); -1: not UTF-8 or too long */
static int u8to16(const char *s, unsigned short *o, int max)
{
    const unsigned char *p = (const unsigned char *)s; int n = 0;
    while (*p) {
        unsigned long c; int k;
        if (*p < 0x80) { c = *p; k = 0; }
        else if ((*p & 0xe0) == 0xc0) { c = *p & 0x1f; k = 1; }
        else if ((*p & 0xf0) == 0xe0) { c = *p & 0x0f; k = 2; }
        else if ((*p & 0xf8) == 0xf0) { c = *p & 0x07; k = 3; }
        else return -1;
        p++;
        while (k--) { if ((*p & 0xc0) != 0x80) return -1; c = c << 6 | (*p++ & 0x3f); }
        if (c >= 0x10000) {
            if (n + 2 > max) return -1;
            c -= 0x10000; o[n++] = 0xd800 | c >> 10; o[n++] = 0xdc00 | (c & 0x3ff);
        } else { if (n + 1 > max) return -1; o[n++] = c; }
    }
    return n;
}
static void u16to8(const unsigned short *u, int n, char *o, int sz)
{
    int i, k = 0;
    for (i = 0; i < n && u[i] && u[i] != 0xffff; i++) {
        unsigned long c = u[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && u[i + 1] >= 0xdc00 && u[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (u[++i] - 0xdc00);
        if (k + 5 > sz) break;
        if (c < 0x80) o[k++] = c;
        else if (c < 0x800) { o[k++] = 0xc0 | c >> 6; o[k++] = 0x80 | (c & 0x3f); }
        else if (c < 0x10000) { o[k++] = 0xe0 | c >> 12; o[k++] = 0x80 | (c >> 6 & 0x3f); o[k++] = 0x80 | (c & 0x3f); }
        else { o[k++] = 0xf0 | c >> 18; o[k++] = 0x80 | (c >> 12 & 0x3f); o[k++] = 0x80 | (c >> 6 & 0x3f); o[k++] = 0x80 | (c & 0x3f); }
    }
    o[k] = 0;
}
/* a name FAT can hold */
static int vd_name_ok(const char *s)
{
    unsigned short u[256]; int n = strlen(s); const char *p;
    if (!n || !strcmp(s, ".") || !strcmp(s, "..") || !strncmp(s, ".srusb-", 7)) return 0;
    if (s[n - 1] == '.' || s[n - 1] == ' ') return 0;
    for (p = s; *p; p++) if ((unsigned char)*p < 32 || strchr("\\/:*?\"<>|", *p)) return 0;
    return u8to16(s, u, 255) > 0;
}
static int lfn_entries(const char *s) { unsigned short u[256]; return (u8to16(s, u, 255) + 12) / 13; }
static int up_alnum(int c) { return c >= 'a' && c <= 'z' ? c - 32 : (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c : 0; }
/* the short name of the n-th entry of a directory: BASE~N.EXT (unique by N) */
static void vd_short(const char *name, int n, unsigned char *sn)
{
    char base[9], ext[4], tail[12]; const char *dot = strrchr(name, '.'), *p; int bl = 0, el = 0, tl;
    for (p = name; *p && (p != dot || dot == name) && bl < 6; p++) if (up_alnum((unsigned char)*p)) base[bl++] = up_alnum((unsigned char)*p);
    if (!bl) base[bl++] = '_';
    if (dot && dot != name) for (p = dot + 1; *p && el < 3; p++) if (up_alnum((unsigned char)*p)) ext[el++] = up_alnum((unsigned char)*p);
    tl = snprintf(tail, sizeof tail, "~%d", n);
    if (bl + tl > 8) bl = 8 - tl;
    memset(sn, ' ', 11); memcpy(sn, base, bl); memcpy(sn + bl, tail, tl); memcpy(sn + 8, ext, el);
}
static unsigned char lfn_sum(const unsigned char *sn)
{
    unsigned char s = 0; int i;
    for (i = 0; i < 11; i++) s = ((s & 1) << 7) + (s >> 1) + sn[i];
    return s;
}
static const int LFN_AT[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
/* FAT times are UTC: pcfs of the server (mounted with timezone=-10800 by utdomount) writes UTC and
   shows a local time written by this host 3 h ahead */
static unsigned fat_dt(time_t t)
{
    struct tm m; gmtime_r(&t, &m);
    if (m.tm_year < 80) return 0x00210000;                     /* 1980-01-01 */
    return (unsigned)((m.tm_year - 80) << 9 | (m.tm_mon + 1) << 5 | m.tm_mday) << 16 |
           (m.tm_hour << 11 | m.tm_min << 5 | m.tm_sec / 2);
}
static time_t fat_time(unsigned dt)
{
    struct tm m; unsigned d = dt >> 16, t = dt & 0xffff;
    memset(&m, 0, sizeof m);
    m.tm_year = 80 + (d >> 9); m.tm_mon = ((d >> 5) & 15) - 1; m.tm_mday = d & 31;
    m.tm_hour = t >> 11; m.tm_min = (t >> 5) & 63; m.tm_sec = (t & 31) * 2;
    return timegm(&m);
}
static unsigned char *dirent(unsigned char *e, const unsigned char *sn, int attr, unsigned cl, unsigned size, unsigned dt)
{
    memcpy(e, sn, 11); e[11] = attr; memset(e + 12, 0, 20);
    w16(e + 14, dt); w16(e + 16, dt >> 16); w16(e + 18, dt >> 16);
    w16(e + 20, cl >> 16); w16(e + 22, dt); w16(e + 24, dt >> 16); w16(e + 26, cl); w32(e + 28, size);
    return e + 32;
}
static unsigned char *lfn(unsigned char *e, const char *name, const unsigned char *sn)
{
    unsigned short u[256]; int n = u8to16(name, u, 255), ne = (n + 12) / 13, k, i; unsigned char ck = lfn_sum(sn);
    for (k = ne; k >= 1; k--, e += 32) {
        memset(e, 0, 32);
        e[0] = k | (k == ne ? 0x40 : 0); e[11] = 0x0f; e[13] = ck;
        for (i = 0; i < 13; i++) { int x = (k - 1) * 13 + i; w16(e + LFN_AT[i], x < n ? u[x] : x == n ? 0 : 0xffff); }
    }
    return e;
}

/* ---------- the folder tree ---------- */
static int vd_node(struct vdisk *v, const char *name, int parent, int dir, unsigned long long size, time_t mt)
{
    struct vn *n;
    if (v->nn == v->ncap) {
        v->ncap = v->ncap ? v->ncap * 2 : 256;
        v->nd = realloc(v->nd, v->ncap * sizeof *v->nd);
    }
    n = &v->nd[v->nn]; memset(n, 0, sizeof *n);
    n->name = strdup(name); n->parent = parent; n->dir = dir; n->size = dir ? 0 : size; n->fdt = fat_dt(mt);
    return v->nn++;
}
static void vd_hstat(struct vn *n, const struct stat *s)
{
    n->hsz = s->st_size; n->hmt = s->st_mtim.tv_sec * 1000000000LL + s->st_mtim.tv_nsec; n->hino = s->st_ino;
}
/* 1: the file of node n at p has changed on this host since the volume took it (gone: 0) */
static int vd_hchanged(const struct vn *n, const char *p)
{
    struct stat s; struct vn x;
    if (lstat(p, &s) < 0) return 0;
    vd_hstat(&x, &s);
    return x.hsz != n->hsz || x.hmt != n->hmt || x.hino != n->hino;
}
/* a name as FAT compares it: case folded (Latin, Cyrillic), hashed */
static unsigned long long fold_hash(const char *name)
{
    unsigned short u[256]; int n = u8to16(name, u, 255), k;
    for (k = 0; k < n; k++) {
        if (u[k] >= 'A' && u[k] <= 'Z') u[k] += 32;
        else if (u[k] >= 0x410 && u[k] <= 0x42f) u[k] += 0x20;
        else if (u[k] >= 0x400 && u[k] <= 0x40f) u[k] += 0x50;
    }
    return fnv(u, n > 0 ? n * 2 : 0, 14695981039346656037ULL);
}
/* walk the folder: nodes (build) and the signature of what is there. Not in the volume: what this
   host cannot read (the server would see zeros or an empty directory and could write them back),
   a name equal to an earlier one but for the case (FAT does not tell them apart) */
static void vd_walk(struct vdisk *v, const char *dp, int parent, int depth, int build, int *count)
{
    DIR *dd; struct dirent *e; char p[PATH_MAX]; struct stat s;
    unsigned long long *seen = 0; int nseen = 0, cseen = 0;
    if (!(dd = opendir(dp))) return;
    while ((e = readdir(dd))) {
        int i = -1, isdir, k; unsigned long long fh;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (snprintf(p, sizeof p, "%s/%s", dp, e->d_name) >= (int)sizeof p || lstat(p, &s) < 0) continue;
        if (S_ISLNK(s.st_mode) && (stat(p, &s) < 0 || S_ISDIR(s.st_mode))) { if (build) v->skipped++; continue; }
        if (!S_ISDIR(s.st_mode) && !S_ISREG(s.st_mode)) continue;
        isdir = S_ISDIR(s.st_mode);
        if (!vd_name_ok(e->d_name) || (!isdir && s.st_size > 0xffffffffLL) || *count >= VD_MAXN || depth > 60 ||
            access(p, isdir ? R_OK | X_OK : R_OK) < 0) {
            if (build) { v->skipped++; if (verbose) logm("not in the volume: %s", p); }
            continue;
        }
        fh = fold_hash(e->d_name);
        for (k = 0; k < nseen && seen[k] != fh; k++) ;
        if (k < nseen) {
            if (build) { v->skipped++; logm("not in the volume (the same name but for the case): %s", p); }
            continue;
        }
        if (nseen == cseen) { cseen = cseen ? cseen * 2 : 64; seen = realloc(seen, cseen * sizeof *seen); }
        seen[nseen++] = fh;
        (*count)++;
        {   unsigned long long h = fnv(p, strlen(p) + 1, 14695981039346656037ULL);
            long long m[5]; m[0] = isdir ? 0 : s.st_size; m[1] = s.st_mtime; m[2] = isdir;
            m[3] = s.st_ctime; m[4] = s.st_mode;     /* chmod: unreadable now — plug in anew */
            v->sig += fnv(m, sizeof m, h);                   /* a sum: the order does not matter */
        }
        if (build) { i = vd_node(v, e->d_name, parent, isdir, s.st_size, s.st_mtime); vd_hstat(&v->nd[i], &s); }
        if (isdir) vd_walk(v, p, i, depth + 1, build, count);
    }
    closedir(dd);
    free(seen);
}
static unsigned long long vd_scan(struct vdisk *v)
{
    unsigned long long keep = v->sig, s; int n = 0;
    v->sig = 0; vd_walk(v, v->path, -1, 0, 0, &n); s = v->sig; v->sig = keep;
    return s;
}
/* the current path on this host of node i (vd_sync moves nodes: tmp, cur) */
static void vd_opath(struct vdisk *v, int i, char *o, int sz)
{
    if (v->nd[i].cur) snprintf(o, sz, "%s", v->nd[i].cur);
    else if (v->nd[i].tmp) snprintf(o, sz, "%s/.srusb-move-%d", v->path, i);
    else if (v->nd[i].parent < 0) snprintf(o, sz, "%s", v->path);
    else {
        int l; vd_opath(v, v->nd[i].parent, o, sz); l = strlen(o);
        snprintf(o + l, sz - l, "/%s", v->nd[i].name);
    }
}
static void vd_close_fd(struct vdisk *v) { if (v->fd >= 0) close(v->fd); v->fd = -1; v->fdn = -1; }
static int vd_fd(struct vdisk *v, int node)
{
    char p[PATH_MAX];
    if (v->fdn == node && v->fd >= 0) return v->fd;
    vd_close_fd(v);
    vd_opath(v, node, p, sizeof p);
    v->fd = open(p, O_RDONLY); v->fdn = node;
    return v->fd;
}
static void vd_free_nodes(struct vdisk *v)
{
    int i;
    for (i = 0; i < v->nn; i++) { free(v->nd[i].name); free(v->nd[i].cur); }
    free(v->nd); v->nd = 0; v->nn = v->ncap = 0;
}

/* ---------- the volume ---------- */
static unsigned vd_fat(struct vdisk *v, unsigned c) { return le32(v->meta + (size_t)v->rsv * VD_SEC + (size_t)c * 4) & 0x0fffffff; }
static void vd_setfat(struct vdisk *v, unsigned c, unsigned long x)
{
    w32(v->meta + (size_t)v->rsv * VD_SEC + (size_t)c * 4, x);
    w32(v->meta + ((size_t)v->rsv + v->fatsz) * VD_SEC + (size_t)c * 4, x);
}
static int vd_okcl(struct vdisk *v, unsigned c) { return c >= 2 && c < v->ncl + 2; }

/* make the volume of the folder (again) */
static int vd_make(struct vdisk *v)
{
    int i, n = 0, *kc, *ks, *kl; unsigned long long used32 = 0, used64 = 0, used, need;
    unsigned next, dt = fat_dt(time(0)); const char *b; unsigned char *bs;
    vd_close_fd(v); vd_free_nodes(v);
    free(v->meta); free(v->cm); v->meta = 0; v->cm = 0;
    if (ftruncate(v->ofd, 0) < 0) return -1;
    v->skipped = 0; v->sig = 0; v->dirty = v->syncnow = 0; v->st = 0; v->hchg_t = 0;
    b = strrchr(v->path, '/'); b = b && b[1] ? b + 1 : v->path;
    vd_node(v, b, -1, 1, 0, time(0));
    vd_walk(v, v->path, 0, 0, 1, &n);
    /* the children of each directory (index order) */
    kc = calloc(v->nn, sizeof *kc); ks = calloc(v->nn + 1, sizeof *ks); kl = malloc(v->nn * sizeof *kl);
    for (i = 1; i < v->nn; i++) kc[v->nd[i].parent]++;
    for (i = 0; i < v->nn; i++) ks[i + 1] = ks[i] + kc[i];
    memset(kc, 0, v->nn * sizeof *kc);
    for (i = 1; i < v->nn; i++) { int p = v->nd[i].parent; kl[ks[p] + kc[p]++] = i; }
    /* sizes: directories in entries, files in clusters of 32 and 64 KiB */
    for (i = 0; i < v->nn; i++) {
        struct vn *x = &v->nd[i];
        if (x->dir) {
            int k; unsigned long long e = 2;
            for (k = ks[i]; k < ks[i + 1]; k++) e += lfn_entries(v->nd[kl[k]].name) + 1;
            x->size = e * 32;                            /* for the layout only */
        }
        used32 += x->size ? (x->size + 32767) / 32768 : (unsigned)x->dir;
        used64 += x->size ? (x->size + 65535) / 65536 : (unsigned)x->dir;
    }
    /* FAT32 needs 65525 clusters at least; 32 KiB clusters up to 8 GiB, then 64 KiB */
    v->cs = 32768; used = used32;
    if ((used32 * 32768 + VD_FREE) / 32768 > 262144) { v->cs = 65536; used = used64; }
    v->spc = v->cs / VD_SEC;
    need = used + VD_FREE / v->cs;
    if (need < 66000) need = 66000;
    if (need > 0x0ffffff0) { logm("%s: too large", v->path); free(kc); free(ks); free(kl); return -1; }
    v->ncl = need;
    v->fatsz = ((unsigned long long)(v->ncl + 2) * 4 + VD_SEC - 1) / VD_SEC;
    v->rsv = 32;
    v->data0 = v->rsv + 2ULL * v->fatsz;
    if (v->data0 % v->spc) { v->rsv += v->spc - v->data0 % v->spc; v->data0 = v->rsv + 2ULL * v->fatsz; }
    v->vsec = v->data0 + (unsigned long long)v->ncl * v->spc;
    v->nsec = VD_PART + v->vsec;
    v->meta = calloc(v->data0, VD_SEC);
    v->cm = calloc(v->ncl + 2, sizeof *v->cm);
    if (!v->meta || !v->cm) { free(kc); free(ks); free(kl); return -1; }
    /* boot sector, FSInfo, their copies */
    bs = v->meta;
    bs[0] = 0xeb; bs[1] = 0x58; bs[2] = 0x90; memcpy(bs + 3, "MSWIN4.1", 8);
    w16(bs + 11, VD_SEC); bs[13] = v->spc; w16(bs + 14, v->rsv); bs[16] = 2; bs[21] = 0xf8;
    w16(bs + 24, 63); w16(bs + 26, 255); w32(bs + 28, VD_PART); w32(bs + 32, v->vsec); w32(bs + 36, v->fatsz);
    w32(bs + 44, 2); w16(bs + 48, 1); w16(bs + 50, 6); bs[64] = 0x80; bs[66] = 0x29; w32(bs + 67, v->volid);
    memcpy(bs + 71, v->label, 11); memcpy(bs + 82, "FAT32   ", 8); bs[510] = 0x55; bs[511] = 0xaa;
    /* clusters: the root first, then the nodes in order; chains are contiguous */
    next = 2;
    for (i = 0; i < v->nn; i++) {
        struct vn *x = &v->nd[i]; unsigned k, m = (x->size + v->cs - 1) / v->cs;
        if (x->dir && !m) m = 1;
        x->first = m ? next : 0;
        for (k = 0; k < m; k++) {
            vd_setfat(v, next + k, k + 1 < m ? next + k + 1 : 0x0fffffff);
            v->cm[next + k].kind = x->dir ? VC_OVL : VC_FILE; v->cm[next + k].node = i; v->cm[next + k].idx = k;
        }
        next += m;
    }
    vd_setfat(v, 0, 0x0ffffff8); vd_setfat(v, 1, 0x0fffffff);
    w32(bs + 512, 0x41615252); w32(bs + 512 + 484, 0x61417272); w32(bs + 512 + 488, v->ncl + 2 - next);
    w32(bs + 512 + 492, next); w32(bs + 512 + 508, 0xaa550000);
    memcpy(bs + 6 * VD_SEC, bs, 2 * VD_SEC);
    /* the directories: into the overlay */
    for (i = 0; i < v->nn; i++) {
        struct vn *x = &v->nd[i]; unsigned char *d, *e, sn[11]; int k, len;
        if (!x->dir) continue;
        len = ((x->size + v->cs - 1) / v->cs ? (x->size + v->cs - 1) / v->cs : 1) * v->cs;
        e = d = calloc(1, len);
        if (i == 0) { memcpy(sn, v->label, 11); e = dirent(e, sn, 0x08, 0, 0, dt); }
        else {
            memset(sn, ' ', 11); sn[0] = '.'; e = dirent(e, sn, 0x10, x->first, 0, x->fdt);
            sn[1] = '.'; e = dirent(e, sn, 0x10, x->parent ? v->nd[x->parent].first : 0, 0, x->fdt);
        }
        for (k = ks[i]; k < ks[i + 1]; k++) {
            struct vn *y = &v->nd[kl[k]];
            vd_short(y->name, k - ks[i] + 1, sn);
            e = lfn(e, y->name, sn);
            e = dirent(e, sn, y->dir ? 0x10 : 0x20, y->first, y->dir ? 0 : y->size, y->fdt);
        }
        if (pwrite(v->ofd, d, len, (off_t)(x->first - 2) * v->cs) != len) { free(d); free(kc); free(ks); free(kl); return -1; }
        free(d);
        x->size = 0;
    }
    free(kc); free(ks); free(kl);
    v->lastw = 0; v->lastscan = dnow();
    logm("%s: volume %llu MiB, %u KiB clusters, %d files and directories%s", v->path,
         v->nsec / 2048, v->cs / 1024, v->nn - 1, v->skipped ? " (some skipped: see vdisk.c)" : "");
    if (v->skipped) logm("%s: %d not in the volume (links to directories, special files, >= 4 GiB, names FAT cannot hold, unreadable, the same name but for the case)", v->path, v->skipped);
    return 0;
}

/* n bytes of cluster c at off */
static void vd_rcl(struct vdisk *v, unsigned c, unsigned off, unsigned char *b, unsigned n)
{
    struct vcl *k = &v->cm[c]; ssize_t r = 0;
    if (k->kind == VC_OVL) r = pread(v->ofd, b, n, (off_t)(c - 2) * v->cs + off);
    else if (k->kind == VC_FILE && vd_fd(v, k->node) >= 0) r = pread(v->fd, b, n, (off_t)k->idx * v->cs + off);
    if (r < 0) r = 0;
    if ((unsigned)r < n) memset(b + r, 0, n - r);
}
static void vd_rsec(struct vdisk *v, unsigned long long s, unsigned char *b)
{
    memset(b, 0, VD_SEC);
    if (s == 0) {                                        /* MBR: one partition, FAT32 LBA */
        unsigned char *p = b + 446;
        w32(b + 440, v->volid); p[1] = 0xfe; p[2] = 0xff; p[3] = 0xff; p[4] = 0x0c; p[5] = 0xfe; p[6] = 0xff; p[7] = 0xff;
        w32(p + 8, VD_PART); w32(p + 12, v->vsec); b[510] = 0x55; b[511] = 0xaa;
    } else if (s >= VD_PART && s < v->nsec) {
        s -= VD_PART;
        if (s < v->data0) memcpy(b, v->meta + s * VD_SEC, VD_SEC);
        else vd_rcl(v, 2 + (s - v->data0) / v->spc, ((s - v->data0) % v->spc) * VD_SEC, b, VD_SEC);
    }
}
/* the cluster into the overlay (copy on write) */
static int vd_cow(struct vdisk *v, unsigned c)
{
    unsigned char *b;
    if (v->cm[c].kind == VC_OVL) return 0;
    if (!(b = malloc(v->cs))) return -1;
    vd_rcl(v, c, 0, b, v->cs);
    if (pwrite(v->ofd, b, v->cs, (off_t)(c - 2) * v->cs) != (ssize_t)v->cs) { free(b); return -1; }
    free(b); v->cm[c].kind = VC_OVL;
    return 0;
}
static int vd_wsec(struct vdisk *v, unsigned long long s, const unsigned char *b)
{
    v->dirty = 1; v->lastw = dnow();
    if (s < VD_PART || s >= v->nsec) return 0;           /* the MBR and the gap: not kept */
    s -= VD_PART;
    if (s < v->data0) { memcpy(v->meta + s * VD_SEC, b, VD_SEC); return 0; }
    {   unsigned c = 2 + (s - v->data0) / v->spc, off = ((s - v->data0) % v->spc) * VD_SEC;
        if (vd_cow(v, c) < 0 || pwrite(v->ofd, b, VD_SEC, (off_t)(c - 2) * v->cs + off) != VD_SEC) return -1;
    }
    return 0;
}

/* ---------- the server's changes -> the folder ---------- */
struct ne { char *name, *path; int parent, dir, old; unsigned first, fdt; unsigned long long size; };
static int ne_add(struct ne **e, int *n, int *cap)
{
    if (*n == *cap) { *cap = *cap ? *cap * 2 : 256; *e = realloc(*e, *cap * sizeof **e); }
    memset(&(*e)[*n], 0, sizeof **e);
    return (*n)++;
}
/* the tree of the volume as the server left it */
static int vd_parse(struct vdisk *v, struct ne **pe, int *pn)
{
    struct ne *e = 0; int n = 0, cap = 0, j; unsigned char *vis, *buf;
    unsigned maxcl = (1u << 21) / v->cs;                 /* a directory: 2 MiB at most */
    vis = calloc((v->ncl + 2) / 8 + 1, 1); buf = malloc((size_t)maxcl * v->cs);
    j = ne_add(&e, &n, &cap);
    e[j].name = strdup(v->nd[0].name); e[j].path = strdup(v->path); e[j].parent = -1; e[j].dir = 1;
    e[j].first = le32(v->meta + 44);
    for (j = 0; j < n; j++) {
        unsigned c = e[j].first, k = 0, len; unsigned char *p, ck = 0; unsigned short lf[20 * 13];
        int lok = 0, expect = 0, lmax = 0;
        if (!e[j].dir) continue;
        while (vd_okcl(v, c) && k < maxcl && !(vis[c / 8] & 1 << (c % 8))) {
            vis[c / 8] |= 1 << (c % 8);
            vd_rcl(v, c, 0, buf + (size_t)k * v->cs, v->cs); k++; c = vd_fat(v, c);
        }
        len = k * v->cs;
        for (p = buf; p < buf + len; p += 32) {
            char nm[1024]; int x;
            if (p[0] == 0) break;
            if (p[0] == 0xe5) { lok = 0; continue; }
            if ((p[11] & 0x3f) == 0x0f) {                    /* a part of a long name */
                int ord = p[0] & 0x3f, i;
                if (ord < 1 || ord > 20) { lok = 0; continue; }
                if (p[0] & 0x40) { lok = 1; ck = p[13]; lmax = ord * 13; memset(lf, 0xff, sizeof lf); }
                else if (!lok || ord != expect || p[13] != ck) { lok = 0; continue; }
                for (i = 0; i < 13; i++) lf[(ord - 1) * 13 + i] = le16(p + LFN_AT[i]);
                expect = ord - 1;
                continue;
            }
            if (p[11] & 0x08) { lok = 0; continue; }         /* the volume label */
            if (p[0] == '.' && (p[1] == ' ' || (p[1] == '.' && p[2] == ' '))) { lok = 0; continue; }
            if (lok && expect == 0 && lfn_sum(p) == ck) u16to8(lf, lmax, nm, sizeof nm);
            else {                                           /* the short name (lower case: NT flags) */
                int i, l = 0;
                for (i = 0; i < 8 && p[i] != ' '; i++) {
                    int ch = i == 0 && p[0] == 0x05 ? 0xe5 : p[i];
                    nm[l++] = ch >= 0x80 ? '_' : (p[12] & 0x08) && ch >= 'A' && ch <= 'Z' ? ch + 32 : ch;
                }
                if (p[8] != ' ') {
                    nm[l++] = '.';
                    for (i = 8; i < 11 && p[i] != ' '; i++)
                        nm[l++] = p[i] >= 0x80 ? '_' : (p[12] & 0x10) && p[i] >= 'A' && p[i] <= 'Z' ? p[i] + 32 : p[i];
                }
                nm[l] = 0;
            }
            lok = 0;
            if (!nm[0] || strchr(nm, '/') || !strcmp(nm, ".") || !strcmp(nm, "..")) continue;
            x = ne_add(&e, &n, &cap);
            e[x].name = strdup(nm); e[x].parent = j; e[x].dir = (p[11] & 0x10) != 0;
            e[x].first = le16(p + 20) << 16 | le16(p + 26); e[x].size = e[x].dir ? 0 : le32(p + 28);
            e[x].fdt = le16(p + 24) << 16 | le16(p + 22);
            e[x].path = malloc(strlen(e[j].path) + strlen(nm) + 2); sprintf(e[x].path, "%s/%s", e[j].path, nm);
        }
    }
    free(vis); free(buf);
    *pe = e; *pn = n;
    return 0;
}
/* file x of the new tree differs from node i: size, or a cluster that is not i's own data */
static int vd_changed(struct vdisk *v, struct ne *x, int i)
{
    unsigned long long k, m = (x->size + v->cs - 1) / v->cs; unsigned c = x->first;
    if (x->size != v->nd[i].size) return 1;
    for (k = 0; k < m; k++, c = vd_fat(v, c))
        if (!vd_okcl(v, c) || v->cm[c].kind != VC_FILE || v->cm[c].node != i || v->cm[c].idx != k) return 1;
    return 0;
}
static void vd_settime(const char *p, unsigned fdt)
{
    struct timeval tv[2]; tv[0].tv_sec = tv[1].tv_sec = fat_time(fdt); tv[0].tv_usec = tv[1].tv_usec = 0;
    utimes(p, tv);
}
/* the file from the volume: a temporary file next to it, renamed over */
static int vd_wfile(struct vdisk *v, struct ne *x)
{
    char t[PATH_MAX], *sl; unsigned char *b = malloc(v->cs); unsigned long long left = x->size;
    unsigned c = x->first; int fd, ok = 1; struct stat s; mode_t mode = 0644;
    snprintf(t, sizeof t, "%s", x->path); sl = strrchr(t, '/');
    snprintf(sl + 1, sizeof t - (sl + 1 - t), ".srusb-w");
    if (stat(x->path, &s) == 0) mode = s.st_mode & 07777;
    if (!b || (fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, mode)) < 0) { free(b); return -1; }
    while (left > 0 && ok) {
        unsigned k = left < v->cs ? left : v->cs;
        if (vd_okcl(v, c)) vd_rcl(v, c, 0, b, k); else memset(b, 0, k);
        if (write(fd, b, k) != (ssize_t)k) ok = 0;
        left -= k; if (vd_okcl(v, c)) c = vd_fat(v, c);
    }
    if (close(fd) < 0) ok = 0;
    free(b);
    if (!ok || rename(t, x->path) < 0) { unlink(t); return -1; }
    vd_settime(x->path, x->fdt);
    return 0;
}
static void vd_sync(struct vdisk *v)
{
    struct ne *e; int n, i, j, *byfirst, nnew = 0, nch = 0, nmv = 0, ndel = 0, nerr = 0, ncoll = 0;
    char p[PATH_MAX], q[PATH_MAX]; struct stat st;
    if (stat(v->path, &st) < 0 || !S_ISDIR(st.st_mode)) {
        /* the folder is away (renamed, deleted, its drive pulled out): keep the changes, try again
           every second; vd_ticks gives the drive back after VD_GONE s */
        if (!v->gone_t) { v->gone_t = dnow(); logm("%s: no folder: the session's changes wait for it", v->path); }
        v->lastw = dnow() - VD_QUIET + 1;
        return;
    }
    if (v->gone_t) { logm("%s: the folder is back: its changes are applied", v->path); v->gone_t = 0; }
    v->dirty = v->syncnow = 0;
    if (le16(v->meta + 11) != VD_SEC || v->meta[13] != v->spc || le32(v->meta + 36) != v->fatsz ||
        le32(v->meta + 32) != v->vsec) {
        logm("%s: the volume was formatted anew on the server: the changes are not applied", v->path);
        return;
    }
    vd_close_fd(v);
    vd_parse(v, &e, &n);
    /* the new entries <-> the nodes: by the first cluster, empty files by the name */
    byfirst = malloc((v->ncl + 2) * sizeof *byfirst);
    for (i = 0; i < (int)v->ncl + 2; i++) byfirst[i] = -1;
    for (i = 0; i < v->nn; i++) {
        v->nd[i].match = -1; v->nd[i].tmp = 0; free(v->nd[i].cur); v->nd[i].cur = 0;
        if (i && v->nd[i].first && vd_okcl(v, v->nd[i].first)) byfirst[v->nd[i].first] = i;
    }
    e[0].old = 0; v->nd[0].match = 0;
    for (j = 1; j < n; j++) {
        e[j].old = -1;
        if (e[j].first && vd_okcl(v, e[j].first) && (i = byfirst[e[j].first]) > 0 && v->nd[i].match < 0 &&
            v->nd[i].dir == e[j].dir) { e[j].old = i; v->nd[i].match = j; }
    }
    for (j = 1; j < n; j++) {
        int pi = e[e[j].parent].old;
        if (e[j].old >= 0 || e[j].first || e[j].dir || pi < 0) continue;
        for (i = 1; i < v->nn; i++)
            if (v->nd[i].parent == pi && !v->nd[i].first && !v->nd[i].dir && v->nd[i].match < 0 &&
                !strcmp(v->nd[i].name, e[j].name)) { e[j].old = i; v->nd[i].match = j; break; }
    }
    free(byfirst);
    /* 1: renamed or moved: out of the way (the top of the folder) */
    for (i = 1; i < v->nn; i++) {
        j = v->nd[i].match;
        if (j < 0 || (v->nd[v->nd[i].parent].match == e[j].parent && !strcmp(v->nd[i].name, e[j].name))) continue;
        vd_opath(v, i, p, sizeof p);
        snprintf(q, sizeof q, "%s/.srusb-move-%d", v->path, i);
        if (rename(p, q) < 0) { logm("%s: rename %s: %s", v->path, p, strerror(errno)); nerr++; continue; }
        v->nd[i].tmp = 1;
    }
    /* 2: deleted (the children first) */
    for (i = v->nn - 1; i >= 1; i--) {
        if (v->nd[i].match >= 0) continue;
        vd_opath(v, i, p, sizeof p);
        if (!v->nd[i].dir && vd_hchanged(&v->nd[i], p)) {
            logm("%s: deleted on the server, changed on this host: kept", p); ncoll++; continue;
        }
        if ((v->nd[i].dir ? rmdir(p) : unlink(p)) < 0 && errno != ENOENT) {
            logm("%s: delete %s: %s", v->path, p, strerror(errno)); nerr++;
        } else { ndel++; logm("deleted on the server: %s", p); }
    }
    /* 3: the new tree in order (parents first): new directories, moved in, file contents */
    for (j = 1; j < n; j++) {
        struct ne *x = &e[j]; int conf = 0;
        i = x->old;
        if (i >= 0 && v->nd[i].tmp) {
            snprintf(q, sizeof q, "%s/.srusb-move-%d", v->path, i);
            if (rename(q, x->path) < 0) { logm("%s: rename to %s: %s", v->path, x->path, strerror(errno)); nerr++; }
            else { nmv++; logm("moved on the server: %s", x->path); }
            v->nd[i].tmp = 0; v->nd[i].cur = strdup(x->path);
        }
        if (i < 0 && x->dir) {
            if (mkdir(x->path, 0755) < 0 && errno != EEXIST) { logm("%s: mkdir: %s", x->path, strerror(errno)); nerr++; }
            else { nnew++; logm("new on the server: %s/", x->path); }
        }
        if (x->dir) continue;
        if (i >= 0 && vd_changed(v, x, i) && vd_hchanged(&v->nd[i], x->path)) {
            /* changed on both sides: this host's file is kept, the session's goes next to it */
            logm("%s: changed on the server and on this host: kept, the session's file -> .from-session", x->path);
            i = -1; conf = 1;
        }
        if (i < 0) {                         /* new: a file of this host not in the volume is kept */
            struct stat hs; int k; char *base = strdup(x->path);
            for (k = 1; lstat(x->path, &hs) == 0 && k < 100; k++) {
                char *np = malloc(strlen(base) + 32);
                sprintf(np, k == 1 ? "%s.from-session" : "%s.from-session%d", base, k);
                if (k == 1 && conf) ncoll++;
                else if (k == 1) { logm("%s: on this host and not in the volume: kept, the session's file -> .from-session", base); ncoll++; }
                free(x->path); x->path = np;
            }
            free(base);
        }
        if (i < 0 || vd_changed(v, x, i)) {
            if (vd_wfile(v, x) < 0) { logm("%s: write: %s", x->path, strerror(errno)); nerr++; }
            else if (i < 0) { nnew++; logm("new on the server: %s (%llu bytes)", x->path, x->size); }
            else { nch++; logm("changed on the server: %s (%llu bytes)", x->path, x->size); }
        } else if (x->fdt != v->nd[i].fdt) vd_settime(x->path, x->fdt);
    }
    vd_close_fd(v);
    /* 4: the new tree is the base; file clusters are the files' data again */
    {   unsigned c;
        for (c = 2; c < v->ncl + 2; c++) if (v->cm[c].kind == VC_FILE) v->cm[c].kind = VC_ZERO;
        for (j = 1; j < n; j++) {
            unsigned long long k, m = (e[j].size + v->cs - 1) / v->cs;
            if (e[j].dir) continue;
            for (k = 0, c = e[j].first; k < m && vd_okcl(v, c); k++, c = vd_fat(v, c)) {
                if (v->cm[c].kind == VC_OVL)
#ifdef _WIN32
                    w_punch(v->ofd, (off_t)(c - 2) * v->cs, v->cs);
#else
                    fallocate(v->ofd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, (off_t)(c - 2) * v->cs, v->cs);
#endif
                v->cm[c].kind = VC_FILE; v->cm[c].node = j; v->cm[c].idx = k;
            }
        }
    }
    vd_free_nodes(v);
    v->nd = calloc(n, sizeof *v->nd); v->nn = v->ncap = n;
    for (j = 0; j < n; j++) {
        struct vn *x = &v->nd[j];
        x->name = e[j].name; x->parent = e[j].parent; x->dir = e[j].dir; x->size = e[j].size;
        x->first = e[j].first; x->fdt = e[j].fdt;
        if (!x->dir && lstat(e[j].path, &st) == 0) vd_hstat(x, &st);
        free(e[j].path);
    }
    free(e);
    v->sig = vd_scan(v); v->lastscan = dnow();
    if (ncoll) v->sig = 0;                   /* names differ from the volume's: plug in anew, made from this host */
    if (nnew || nch || nmv || ndel || nerr || ncoll) {
        logm("%s: from the server: %d new, %d changed, %d moved or renamed, %d deleted%s", v->path, nnew, nch, nmv,
             ndel, nerr ? " - with errors" : "");
        event("note sync\t%s\t%d\t%d\t%d\t%d\t%s%s", v->path, nnew, nch, nmv, ndel, ncoll ? "c" : "", nerr ? "e" : "");
    }
}

/* every poll: apply the server's writes; 1 - the folder has changed on this host and then kept still
   for a scan (a log written all the time: plugged in anew once in VD_HMAX s): plug in anew */
static int vd_tick(struct vdisk *v)
{
    double t = dnow(); unsigned long long s;
    if (v->dirty && (v->syncnow || t - v->lastw >= VD_QUIET)) vd_sync(v);
    if (!v->dirty && t - v->lastw >= VD_SETTLE && t - v->lastscan >= (v->nn > 20000 ? 15 : 3)) {
        v->lastscan = t;
        if ((s = vd_scan(v)) == v->sig) { v->hchg_t = 0; return 0; }
        if (!v->hchg_t || s != v->hsig) {
            if (!v->hchg_t) v->hchg_t = t;
            v->hsig = s;
            if (t - v->hchg_t < VD_HMAX) return 0;
        }
        v->hchg_t = 0;
        return 1;
    }
    return 0;
}

/* ---------- SCSI over Bulk-Only Transport ---------- */
static void vd_sense(struct vdisk *v, int sk, int asc, int ascq) { v->sk = sk; v->asc = asc; v->ascq = ascq; v->status = sk ? 1 : 0; }
static int vd_room(struct vdisk *v, unsigned n)
{
    if (n <= v->bcap) return 0;
    if (n > VD_MAXIO) return -1;
    v->buf = realloc(v->buf, n); v->bcap = n;
    return v->buf ? 0 : -1;
}
static void vd_cbw(struct vdisk *v, const unsigned char *w)
{
    const unsigned char *cb = w + 15; unsigned char *o; unsigned n = 0, al;
    v->tag = le32(w + 4); v->dlen = le32(w + 8); v->op = cb[0];
    v->blen = v->bpos = 0; vd_room(v, 4096); o = v->buf; memset(o, 0, 256);
    vd_sense(v, 0, 0, 0);
    switch (cb[0]) {
    case 0x00: case 0x1e: case 0x1b: case 0x2f: break;   /* TEST UNIT READY, PREVENT ALLOW, START STOP, VERIFY */
    case 0x35: v->syncnow = 1; break;                    /* SYNCHRONIZE CACHE */
    case 0x03:                                           /* REQUEST SENSE */
        o[0] = 0x70; o[2] = v->sk; o[7] = 10; o[12] = v->asc; o[13] = v->ascq; n = 18;
        if (cb[4] < n) n = cb[4];
        v->sk = v->asc = v->ascq = 0;
        break;
    case 0x12:                                           /* INQUIRY */
        al = cb[3] << 8 | cb[4];
        if (cb[1] & 1) {
            if (cb[2] == 0) { o[3] = 2; o[4] = 0x00; o[5] = 0x80; n = 6; }
            else if (cb[2] == 0x80) { o[1] = 0x80; o[3] = strlen(v->serial); memcpy(o + 4, v->serial, o[3]); n = 4 + o[3]; }
            else vd_sense(v, 5, 0x24, 0);
        } else {
            o[1] = 0x80; o[2] = 0x02; o[3] = 0x02; o[4] = 31;
            memcpy(o + 8, "srclient", 8); memcpy(o + 16, "Folder          ", 16); memcpy(o + 32, "1.00", 4); n = 36;
        }
        if (al < n) n = al;
        break;
    case 0x1a: o[0] = 3; n = cb[4] < 4 ? cb[4] : 4; break;          /* MODE SENSE(6): no pages */
    case 0x5a: o[1] = 6; al = cb[7] << 8 | cb[8]; n = al < 8 ? al : 8; break;
    case 0x25:                                           /* READ CAPACITY(10) */
        p32(o, v->nsec - 1 > 0xffffffffULL ? 0xffffffffUL : v->nsec - 1); p32(o + 4, VD_SEC); n = 8; break;
    case 0x9e:                                           /* READ CAPACITY(16) */
        if ((cb[1] & 0x1f) != 0x10) { vd_sense(v, 5, 0x20, 0); break; }
        p32(o, (v->nsec - 1) >> 32); p32(o + 4, v->nsec - 1); p32(o + 8, VD_SEC); n = 32;
        al = be32(cb + 10); if (al < n) n = al;
        break;
    case 0x23:                                           /* READ FORMAT CAPACITIES */
        o[3] = 8; p32(o + 4, v->nsec); o[8] = 2; o[10] = VD_SEC >> 8; n = 12;
        al = cb[7] << 8 | cb[8]; if (al < n) n = al;
        break;
    case 0x08: case 0x28: case 0x0a: case 0x2a: {        /* READ, WRITE (6), (10) */
        int six = cb[0] == 0x08 || cb[0] == 0x0a;
        v->lba = six ? (unsigned long)(cb[1] & 0x1f) << 16 | cb[2] << 8 | cb[3] : be32(cb + 2);
        v->cnt = six ? (cb[4] ? cb[4] : 256) : (unsigned)(cb[7] << 8 | cb[8]);
        if (v->lba + v->cnt > v->nsec || vd_room(v, v->cnt * VD_SEC) < 0) { vd_sense(v, 5, 0x21, 0); v->cnt = 0; }
        if (cb[0] == 0x0a || cb[0] == 0x2a) { v->st = v->dlen ? 2 : 3; v->residue = 0; return; }
        {   unsigned k; for (k = 0; k < v->cnt; k++) vd_rsec(v, v->lba + k, v->buf + k * VD_SEC); }
        n = v->cnt * VD_SEC;
        break; }
    default:
        vd_sense(v, 5, 0x20, 0);                         /* INVALID COMMAND OPERATION CODE */
        if (verbose) logm("%s: SCSI %02x not supported", v->path, cb[0]);
    }
    if (n > v->dlen) n = v->dlen;
    v->blen = n;
    v->st = v->dlen && (w[12] & 0x80) ? 1 : 3;
    if (v->st == 3) v->residue = v->dlen;
}
static unsigned long vd_bulk_out(struct vdisk *v, const unsigned char *d, unsigned n)
{
    if (v->st == 0) {
        if (n != 31 || le32(d) != 0x43425355) return E_STALL;
        vd_cbw(v, d);
        return n;
    }
    if (v->st != 2) return E_STALL;
    {   unsigned k = n;
        if (v->blen + k > v->bcap) k = v->bcap > v->blen ? v->bcap - v->blen : 0;
        memcpy(v->buf + v->blen, d, k); v->blen += n;
    }
    if (v->blen >= v->dlen) {
        unsigned k, have = v->blen < v->cnt * VD_SEC ? v->blen / VD_SEC : v->cnt;
        for (k = 0; k < have; k++)
            if (vd_wsec(v, v->lba + k, v->buf + k * VD_SEC) < 0) {
                vd_sense(v, 3, 0x0c, 0); logm("%s: overlay write: %s", v->path, strerror(errno));
                if (dnow() - v->werr_t > 30) { v->werr_t = dnow(); event("note werr\t%s\t%s", v->path, strerror(errno)); }
                break;
            }
        v->residue = v->dlen > v->blen ? v->dlen - v->blen : 0; v->st = 3;
    }
    return n;
}
static unsigned long vd_bulk_in(struct vdisk *v, unsigned char *o, unsigned len, int *dl)
{
    if (v->stall) { v->stall = 0; return E_STALL; }
    if (v->st == 1) {
        unsigned k = v->blen - v->bpos;
        if (!v->blen) { v->st = 3; v->residue = v->dlen; return E_STALL; }     /* a failed command */
        if (k > len) k = len;
        memcpy(o, v->buf + v->bpos, k); v->bpos += k; *dl = k;
        if (v->bpos >= v->blen) {
            v->st = 3; v->residue = v->dlen - v->blen;
            if (v->residue && k == len) v->stall = 1;    /* a full packet: the host waits for more */
        }
        return k;
    }
    if (v->st == 3) {
        p32(o, 0); w32(o, 0x53425355); w32(o + 4, v->tag); w32(o + 8, v->residue); o[12] = v->status;
        v->st = 0; *dl = 13;
        return 13;
    }
    return E_STALL;
}
/* a control request of the device: setup s, data out d; data in -> o */
static unsigned long vd_control(struct dev *d, const unsigned char *s, const unsigned char *dd, unsigned char *o, int *dl)
{
    unsigned rt = s[0], rq = s[1], wv = le16(s + 2), wl = le16(s + 6), n = 0;
    (void)dd;
    if (rt == 0x80 && rq == 6) {                         /* GET_DESCRIPTOR */
        int t = wv >> 8, i = wv & 0xff;
        if (t == 1) { memcpy(o, d->dd, 18); n = 18; }
        else if (t == 2) { memcpy(o, d->cd, d->cdlen); n = d->cdlen; }
        else if (t == 3) {
            const char *str = i == 1 ? d->manuf : i == 2 ? d->prod : i == 3 ? d->serial : 0; int k;
            if (i == 0) { o[0] = 4; o[1] = 3; o[2] = 0x09; o[3] = 0x04; n = 4; }
            else if (!str) return E_STALL;
            else { for (k = 0; str[k] && k < 126; k++) w16(o + 2 + 2 * k, (unsigned char)str[k]); o[0] = n = 2 + 2 * k; o[1] = 3; }
        } else return E_STALL;
    } else if (rt == 0x80 && rq == 0) { o[0] = o[1] = 0; n = 2; }            /* GET_STATUS */
    else if (rt == 0x80 && rq == 8) { o[0] = d->conf; n = 1; }               /* GET_CONFIGURATION */
    else if (rt == 0 && rq == 9) { d->conf = wv; if (d->owner[0]) dev_owner_line(d, "0"); }
    else if ((rt == 1 && rq == 11) || (rt == 2 && rq == 1) || (rt == 0 && rq == 3)) {
        if (rt == 2) d->v->stall = 0;                    /* CLEAR_FEATURE(HALT) */
    }
    else if (rt == 0xa1 && rq == 0xfe) { o[0] = 0; n = 1; }                   /* GET MAX LUN */
    else if (rt == 0x21 && rq == 0xff) { d->v->st = 0; d->v->stall = 0; }    /* Bulk-Only reset */
    else return E_STALL;
    if (n > wl) n = wl;
    *dl = n;
    return n;
}

/* ---------- the device ---------- */
static int vd_n, vd_replug = 1;          /* vd_replug: plug in again when the folder changes */
static void vd_free(struct vdisk *v)
{
    vd_close_fd(v); vd_free_nodes(v);
    free(v->meta); free(v->cm); free(v->buf);
    if (v->ofd >= 0) close(v->ofd);
#ifdef _WIN32
    while (v->nlk > 0) CloseHandle((HANDLE)(intptr_t)v->lk[--v->nlk]);
#else
    while (v->nlk > 0) close(v->lk[--v->nlk]);
#endif
    free(v);
}
/* one folder in one drive: the folder locked exclusive, every folder above it shared - this folder, one
   inside it or one it is inside of, passed already (here or by another srusb, another emulator), do not
   get the lock. A folder above that this user cannot open is not locked */
#ifdef _WIN32
/* Windows: named objects of this session instead of flock — "srusb-ex-HASH" of the folder passed,
   "srusb-in-HASH" of each folder it is inside of (the path case-folded; C: as C:/) */
static void vd_lkname(wchar_t *nm, const char *kind, const char *p, int k)
{
    unsigned long long h = 14695981039346656037ULL; int i;
    for (i = 0; i < k; i++) { h ^= tolower((unsigned char)p[i]); h *= 1099511628211ULL; }
    if (k == 2 && p[1] == ':') { h ^= '/'; h *= 1099511628211ULL; }
    swprintf(nm, 64, L"Local\\srusb-%hs-%016llx", kind, h);
}
static int vd_lock(struct vdisk *v)
{
    int l = strlen(v->path), k; wchar_t nm[64]; HANDLE h;
    for (k = 2; k <= l; k++) {                           /* this one, one above it: passed */
        if (k < l && v->path[k] != '/') continue;
        vd_lkname(nm, "ex", v->path, k);
        if ((h = OpenMutexW(SYNCHRONIZE, FALSE, nm))) { CloseHandle(h); return -1; }
    }
    vd_lkname(nm, "in", v->path, l);                     /* one inside it: passed */
    if ((h = OpenMutexW(SYNCHRONIZE, FALSE, nm))) { CloseHandle(h); return -1; }
    for (k = 2; k <= l && v->nlk < 64; k++) {
        if (k < l && v->path[k] != '/') continue;
        if (k == l - 1 && v->path[k] == '/') continue;  /* C:/ */
        vd_lkname(nm, k == l ? "ex" : "in", v->path, k);
        if ((h = CreateMutexW(0, FALSE, nm))) v->lk[v->nlk++] = (int)(intptr_t)h;
    }
    return 0;
}
#else
static int vd_lock(struct vdisk *v)
{
    char p[PATH_MAX]; int l = strlen(v->path), k, fd;
    for (k = 1; k <= l && v->nlk < 64; k++) {
        if (k < l && v->path[k] != '/') continue;
        snprintf(p, sizeof p, "%.*s", k, v->path);
        if ((fd = open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) < 0) continue;
        if (flock(fd, (k == l ? LOCK_EX : LOCK_SH) | LOCK_NB) < 0) { close(fd); return -1; }
        v->lk[v->nlk++] = fd;
    }
    return 0;
}
#endif
static struct vdisk *vd_new(const char *path)
{
    struct vdisk *v; char rp[PATH_MAX], od[PATH_MAX]; struct stat s; const char *h, *b; int i, l = 0;
    unsigned long long hs;
    if (!realpath(path, rp) || stat(rp, &s) < 0 || !S_ISDIR(s.st_mode)) {
        logm("%s: not a directory", path); event("note notdir\t%s", path); return 0;
    }
    v = calloc(1, sizeof *v); snprintf(v->path, sizeof v->path, "%s", rp); v->fd = -1; v->fdn = -1; v->ofd = -1;
    if (vd_lock(v) < 0) {
        logm("%s: passed already: this folder, one inside it or the one it is inside of (maybe by another emulator)", rp);
        event("note locked\t%s", rp);
        vd_free(v); return 0;
    }
    {   char key[PATH_MAX + 300];                         /* host:/path — the same folder of another host differs */
        gethostname(key, 256); key[255] = 0;
        snprintf(key + strlen(key), sizeof key - strlen(key), ":%s", rp);
        hs = fnv(key, strlen(key), 14695981039346656037ULL);
    }
    v->volid = hs >> 32;
    snprintf(v->serial, sizeof v->serial, "SRDIR%015llX", hs & 0xfffffffffffffffULL);
    /* the label: the folder name, A-Z 0-9 _ - (the server mounts it at /rmdisk/USER/LABEL) */
    b = strrchr(rp, '/'); b = b && b[1] ? b + 1 : "FOLDER";
    memset(v->label, ' ', 11);
    for (i = 0; b[i] && l < 11; i++) {
        unsigned char c0 = b[i], c1 = b[i + 1]; int c = up_alnum(c0), u;
        if ((c0 == 0xd0 || c0 == 0xd1) && (c1 & 0xc0) == 0x80) {    /* Cyrillic: transliterated */
            static const char *tr[32] = { "A", "B", "V", "G", "D", "E", "ZH", "Z", "I", "Y", "K", "L", "M", "N", "O",
                "P", "R", "S", "T", "U", "F", "KH", "TS", "CH", "SH", "SHCH", "", "Y", "", "E", "YU", "YA" };
            const char *t = 0;
            u = (c0 & 0x1f) << 6 | (c1 & 0x3f); i++;
            if (u >= 0x410 && u <= 0x42f) t = tr[u - 0x410];
            else if (u >= 0x430 && u <= 0x44f) t = tr[u - 0x430];
            else if (u == 0x401 || u == 0x451) t = "E";
            for (; t && *t && l < 11; t++) v->label[l++] = *t;
            continue;
        }
        if (c || b[i] == '-' || b[i] == '_') v->label[l++] = c ? c : b[i];
    }
    if (!l) memcpy(v->label, "FOLDER", 6);
    /* the overlay: an unnamed file in the cache directory */
#ifdef _WIN32
    (void)h;
    {   wchar_t la[MAX_PATH]; char u[MAX_PATH * 3];       /* %LOCALAPPDATA%\srclient\cache */
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", la, MAX_PATH)) GetTempPathW(MAX_PATH, la);
        w_utf8(la, u, sizeof u); snprintf(od, sizeof od, "%s/srclient", u); mkdir(od, 0700);
        snprintf(od, sizeof od, "%s/srclient/cache", u);
    }
#else
    if ((h = getenv("XDG_CACHE_HOME")) && *h) snprintf(od, sizeof od, "%s/srclient", h);
    else snprintf(od, sizeof od, "%s/.cache/srclient", getenv("HOME") ? getenv("HOME") : "/tmp");
#endif
    mkdir(od, 0700);
    if ((v->ofd = open(od, O_TMPFILE | O_RDWR, 0600)) < 0) {
        logm("%s: overlay in %s: %s", rp, od, strerror(errno)); vd_free(v); return 0;
    }
    if (vd_make(v) < 0) { logm("%s: the volume is not made", rp); vd_free(v); return 0; }
    return v;
}
static void vd_announce(struct dev *d)
{
    int k;
    for (k = 8; k < 128 && dev_by_n(k); k++) ;
    d->n = k; d->devid = devid++; d->hidden = 0; d->v->st = 0; d->v->stall = 0; d->v->waiting = 1;
    d->cl = -1; d->lost_t = 0;
    logm("%s: folder %s -> terminal %s (addr 1.1.2.%d, serial %s)", d->sys, d->v->path, SN, d->n, d->serial);
    announce(d);
}
/* the folder as a drive of the terminal: "dirN" */
static int vd_add(const char *path)
{
    struct dev *d = 0; struct vdisk *v; int i; const char *b;
    unsigned char dd[18] = { 18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x6b, 0x1d, 0x04, 0x01, 0x00, 0x01, 1, 2, 3, 1 };
    unsigned char cd[32] = { 9, 2, 32, 0, 1, 1, 0, 0x80, 50,  9, 4, 0, 0, 2, 8, 6, 0x50, 0,
                             7, 5, 0x81, 2, 64, 0, 0,  7, 5, 0x02, 2, 64, 0, 0 };
    for (i = 0; i < NDEV; i++) if (devs[i].used && devs[i].v) {
        char rp[PATH_MAX];
        if (realpath(path, rp) && !strcmp(rp, devs[i].v->path)) {
            if (devs[i].drain_t) {                          /* given back, still draining: stays */
                devs[i].drain_t = 0; logm("%s: stays in the session", rp); event("undrain %s", devs[i].sys);
            } else event("note already\t%s", rp);
            return -1;
        }
    }
    for (i = 0; i < NDEV; i++) if (!devs[i].used) { d = &devs[i]; break; }
    if (!d) { logm("%s: too many devices", path); return -1; }
    if (!(v = vd_new(path))) return -1;
    memset(d, 0, sizeof *d);
    d->v = v; d->fd = -1; d->conf = 1; d->nif = 1; d->used = 1; d->cl = -1;
    memcpy(d->dd, dd, 18); memcpy(d->cd, cd, 32); d->cdlen = 32;
    snprintf(d->sys, sizeof d->sys, "dir%d", ++vd_n);
    strcpy(d->manuf, "srclient"); strcpy(d->prod, "Folder"); snprintf(d->serial, sizeof d->serial, "%s", v->serial);
    vd_announce(d);
    b = strrchr(v->path, '/');
    event("dev %s passed dir folder %s %llu %s", d->sys, v->serial, v->nsec * VD_SEC, b && b[1] ? b + 1 : v->path);
    event("path %s %s", d->sys, v->path);
    return 0;
}
/* release: the server's last writes to the folder, then unplugged */
static void vd_release(struct dev *d, const char *why)
{
    if (d->v->dirty) vd_sync(d->v);
    dev_gone(d, why);
    event("del %s%s", d->sys, strstr(why, "gone") ? " gone" : "");   /* gone: the window has the note */
}
/* the activity of the drives for the window (-c): "act SYS io|sync|replug|idle" on a change.
   io — transfers (the last 0.6 s); a folder: sync — the server's writes not applied yet or the
   folder not watched yet (VD_SETTLE after them), replug — plugged in again, the server not here yet */
static void act_events(void)
{
    static const char *N[] = { "idle", "io", "sync", "replug" };
    int i; double t = dnow();
    for (i = 0; i < NDEV; i++) {
        struct dev *d = &devs[i]; int a;
        if (!d->used) continue;
        a = t - d->io_t < 0.6 ? 1 : 0;
        if (d->v) {
            if (d->v->dirty || (d->v->lastw && t - d->v->lastw < VD_SETTLE)) a = 2;
            if (d->hidden || d->v->waiting) a = 3;
        }
        if (d->drain_t) a = 2;                               /* given back: waiting for the server's quiet */
        if (a != d->act) { d->act = a; event("act %s %s", d->sys, N[a]); }
    }
}
/* every poll */
static void vd_ticks(void)
{
    int i; time_t t = time(0);
    act_events();
    for (i = 0; i < NDEV; i++) {
        struct dev *d = &devs[i];
        if (!d->used || !d->v) continue;
        if (d->hidden) {
            if (t >= d->replug) {
                struct stat s;                       /* gone (or not a folder) while unplugged: given back */
                if (stat(d->v->path, &s) < 0 || !S_ISDIR(s.st_mode)) {
                    logm("%s: the folder is gone (unplugged): given back", d->v->path);
                    event("note gone\t%s", d->v->path); dev_release(d); event("del %s gone", d->sys); continue;
                }
                if (vd_make(d->v) < 0) { logm("%s: the volume is not made: released", d->v->path); dev_release(d); event("del %s", d->sys); continue; }
                vd_announce(d);
                event("note replug\t%s", d->v->path);
            }
            continue;
        }
        if (d->v->gone_t && dnow() - d->v->gone_t > VD_GONE) {
            logm("%s: no folder for %.0f s: the session's changes are lost, the drive is given back", d->v->path, VD_GONE);
            event("note lost\t%s", d->v->path);
            d->v->dirty = 0; d->v->gone_t = 0;
            vd_release(d, "the folder is gone");
            continue;
        }
        if (vd_tick(d->v) && vd_replug) {
            struct stat s;
            if (stat(d->v->path, &s) < 0 || !S_ISDIR(s.st_mode)) { event("note gone\t%s", d->v->path); vd_release(d, "the folder is gone"); continue; }
            logm("%s: changed on this host: the drive is plugged in again", d->v->path);
            unannounce(d); d->hidden = 1; d->replug = t + 3;
        }
    }
}

/* ---------- tests without a server ---------- */
/* srusb -T DIR IMG: the volume of DIR into IMG (sparse) — fsck.fat, mtools */
static int vd_test_dump(const char *dir, const char *img)
{
    struct vdisk *v = vd_new(dir); unsigned char b[VD_SEC], z[VD_SEC] = { 0 }; unsigned long long s; int fd;
    if (!v) return 1;
    if ((fd = open(img, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0 || ftruncate(fd, v->nsec * VD_SEC) < 0) { perror(img); return 1; }
    for (s = 0; s < v->nsec; s++) {
        if (s >= VD_PART + v->data0) {                  /* skip zero clusters fast */
            unsigned c = 2 + (s - VD_PART - v->data0) / v->spc;
            if (v->cm[c].kind == VC_ZERO) { s += v->spc - 1; continue; }
        }
        vd_rsec(v, s, b);
        if (memcmp(b, z, VD_SEC) && pwrite(fd, b, VD_SEC, s * VD_SEC) != VD_SEC) { perror(img); return 1; }
    }
    close(fd);
    printf("%s: %llu sectors, serial %s, label %.11s\n", img, v->nsec, v->serial, v->label);
    vd_free(v);
    return 0;
}
#ifndef _WIN32                           /* SEEK_DATA */
/* srusb -S DIR IMG: IMG (made by -T, then changed by mtools) is what the server wrote: its sectors
   go through the write path, then the changes are applied to DIR */
static int vd_test_sync(const char *dir, const char *img)
{
    struct vdisk *v = vd_new(dir); unsigned char a[VD_SEC], b[VD_SEC]; off_t o = 0, end; int fd; long nw = 0;
    if (!v) return 1;
    if ((fd = open(img, O_RDONLY)) < 0) { perror(img); return 1; }
    end = lseek(fd, 0, SEEK_END);
    while ((o = lseek(fd, o, SEEK_DATA)) >= 0 && o < end) {
        off_t h = lseek(fd, o, SEEK_HOLE);
        for (o &= ~(off_t)(VD_SEC - 1); o < h; o += VD_SEC) {
            if (pread(fd, a, VD_SEC, o) != VD_SEC) break;
            vd_rsec(v, o / VD_SEC, b);
            if (memcmp(a, b, VD_SEC)) { vd_wsec(v, o / VD_SEC, a); nw++; }
        }
    }
    /* sectors that became zero inside the meta area (FAT entries freed) */
    {   unsigned long long s;
        for (s = VD_PART; s < VD_PART + v->data0; s++) {
            if (pread(fd, a, VD_SEC, s * VD_SEC) != VD_SEC) break;
            vd_rsec(v, s, b);
            if (memcmp(a, b, VD_SEC)) { vd_wsec(v, s, a); nw++; }
        }
    }
    close(fd);
    printf("%ld sectors written\n", nw);
    vd_sync(v);
    {   unsigned long long s2 = vd_scan(v); printf("after: %d nodes, scan %s\n", v->nn, s2 == v->sig ? "same" : "differs"); }
    vd_free(v);
    return 0;
}
#endif
