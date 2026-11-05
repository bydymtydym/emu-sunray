/*
 * srusbw.h — srusb on Windows (MinGW-w64): the headers, the sockets as Winsock, and the file calls
 * of vdisk.c with UTF-8 paths ('/' or '\') over the wide Windows calls (the ANSI ones lose
 * Cyrillic names): open, stat/lstat, opendir/readdir, access, mkdir, rmdir, unlink, rename (over an
 * existing file), utimes, realpath (the result with '/'), pread/pwrite; the overlay — a sparse
 * temporary file deleted on close. Included instead of the POSIX headers; srusbw.c — the drives.
 */
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winioctl.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <time.h>
#undef PATH_MAX
#define PATH_MAX 1024                    /* UTF-8: a Cyrillic name takes 2 bytes a character */
#undef stat
#undef E_FAIL                           /* winerror.h: srusb.c has its own */

#define sk_close closesocket
#define sk_read(s, b, n) recv((s), (char *)(b), (n), 0)
#define sk_write(s, b, n) send((s), (const char *)(b), (n), 0)
#define poll WSAPoll
#define strcasecmp _stricmp
typedef int socklen_t;

/* errno from GetLastError() */
static int w_errno(DWORD e)
{
    switch (e) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME: return ENOENT;
    case ERROR_ACCESS_DENIED: return EACCES;
    case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return EEXIST;
    case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ENOSPC;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: return EBUSY;
    case ERROR_DIRECTORY: return ENOTDIR;
    default: return EIO;
    }
}
static int w_fail(void) { errno = w_errno(GetLastError()); return -1; }

/* UTF-8 path -> wide, '/' -> '\', repeated separators as one (but a leading \\ — UNC) */
static int w_path(const char *p, wchar_t *w, int sz)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, -1, w, sz), i, k;
    if (n <= 0) { errno = ENOENT; return -1; }
    for (i = k = 0; w[i]; i++) {
        wchar_t c = w[i] == '/' ? '\\' : w[i];
        if (c == '\\' && k > 1 && w[k - 1] == '\\') continue;
        w[k++] = c;
    }
    w[k] = 0;
    return 0;
}
static void w_utf8(const wchar_t *w, char *o, int sz)
{
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, o, sz, 0, 0) <= 0) o[0] = 0;
}

/* stat: what vdisk.c uses of it */
#ifndef S_IFLNK
#define S_IFLNK 0xa000
#endif
#ifndef S_ISLNK
#define S_ISLNK(m) (((m) & 0xf000) == S_IFLNK)
#endif
struct w_stat { long long st_size, st_ino; time_t st_mtime, st_ctime; unsigned st_mode; struct timespec st_mtim; };
static long long w_ft(FILETIME f) { return ((long long)f.dwHighDateTime << 32 | f.dwLowDateTime) - 116444736000000000LL; }
static int w_stat_(const char *p, struct w_stat *s, int link)
{
    wchar_t w[MAX_PATH * 2]; WIN32_FILE_ATTRIBUTE_DATA a; long long m;
    if (w_path(p, w, MAX_PATH * 2) < 0) return -1;
    if (!GetFileAttributesExW(w, GetFileExInfoStandard, &a)) return w_fail();
    memset(s, 0, sizeof *s);
    s->st_size = (long long)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    m = w_ft(a.ftLastWriteTime);
    s->st_mtim.tv_sec = s->st_mtime = m / 10000000; s->st_mtim.tv_nsec = (m % 10000000) * 100;
    s->st_ctime = w_ft(a.ftCreationTime) / 10000000;
    s->st_mode = a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? S_IFDIR | 0755 : S_IFREG | 0644;
    if (link && a.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) s->st_mode = S_IFLNK | 0777;   /* a link, a junction */
    return 0;
}
#define stat w_stat
static int w_stat(const char *p, struct w_stat *s) { return w_stat_(p, s, 0); }
static int lstat(const char *p, struct w_stat *s) { return w_stat_(p, s, 1); }

/* directories */
struct w_dirent { char d_name[1024]; };
typedef struct { HANDLE h; WIN32_FIND_DATAW f; int first; struct w_dirent e; } W_DIR;
#define DIR W_DIR
#define dirent w_dirent
static W_DIR *opendir_w(const char *p)
{
    wchar_t w[MAX_PATH * 2]; W_DIR *d; int n;
    if (w_path(p, w, MAX_PATH * 2 - 3) < 0) return 0;
    n = wcslen(w);
    if (n && w[n - 1] != '\\') w[n++] = '\\';
    w[n++] = '*'; w[n] = 0;
    if (!(d = calloc(1, sizeof *d))) return 0;
    if ((d->h = FindFirstFileW(w, &d->f)) == INVALID_HANDLE_VALUE) { free(d); w_fail(); return 0; }
    d->first = 1;
    return d;
}
static struct w_dirent *readdir_w(W_DIR *d)
{
    if (!d->first && !FindNextFileW(d->h, &d->f)) return 0;
    d->first = 0;
    w_utf8(d->f.cFileName, d->e.d_name, sizeof d->e.d_name);
    return &d->e;
}
static int closedir_w(W_DIR *d) { FindClose(d->h); free(d); return 0; }
#define opendir opendir_w
#define readdir readdir_w
#define closedir closedir_w

/* access: a directory — it can be listed (an unreadable one: not in the volume); a file — it exists */
#undef access
static int access_w(const char *p, int m)
{
    struct w_stat s; W_DIR *d;
    (void)m;
    if (w_stat(p, &s) < 0) return -1;
    if (!(s.st_mode & S_IFDIR)) return 0;
    if (!(d = opendir_w(p))) return -1;
    closedir_w(d); return 0;
}
#define access access_w
#ifndef X_OK
#define X_OK 1
#endif

/* files: always binary; O_TMPFILE: a temporary file in the directory, sparse, deleted on close */
#define O_TMPFILE 0x400000
static int open_w(const char *p, int fl, ...)
{
    wchar_t w[MAX_PATH * 2]; int fd;
    if (w_path(p, w, MAX_PATH * 2 - 40) < 0) return -1;
    if (fl & O_TMPFILE) {
        wchar_t t[MAX_PATH * 2]; HANDLE h; DWORD r;
        if (!GetTempFileNameW(w, L"srv", 0, t)) return w_fail();
        h = CreateFileW(t, GENERIC_READ | GENERIC_WRITE, 0, 0, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, 0);
        if (h == INVALID_HANDLE_VALUE) { DeleteFileW(t); return w_fail(); }
        DeviceIoControl(h, FSCTL_SET_SPARSE, 0, 0, 0, 0, &r, 0);
        if ((fd = _open_osfhandle((intptr_t)h, _O_RDWR | _O_BINARY)) < 0) CloseHandle(h);
        return fd;
    }
    return _wopen(w, fl | O_BINARY | O_NOINHERIT, 0666);
}
#define open(...) open_w(__VA_ARGS__)
static ssize_t w_rw(int fd, void *b, size_t n, long long o, int wr)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd); OVERLAPPED ov; DWORD k = 0;
    memset(&ov, 0, sizeof ov); ov.Offset = (DWORD)o; ov.OffsetHigh = (DWORD)(o >> 32);
    if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    if (!(wr ? WriteFile(h, b, n, &k, &ov) : ReadFile(h, b, n, &k, &ov)))
        return GetLastError() == ERROR_HANDLE_EOF ? 0 : w_fail();
    return k;
}
#define pread(fd, b, n, o) w_rw((fd), (b), (n), (o), 0)
#define pwrite(fd, b, n, o) w_rw((fd), (void *)(b), (n), (o), 1)
#undef ftruncate
#define ftruncate(fd, n) _chsize_s((fd), (n))
/* the overlay's clusters free again (FALLOC_FL_PUNCH_HOLE) */
static void w_punch(int fd, long long o, long long n)
{
    FILE_ZERO_DATA_INFORMATION z; DWORD r;
    z.FileOffset.QuadPart = o; z.BeyondFinalZero.QuadPart = o + n;
    DeviceIoControl((HANDLE)_get_osfhandle(fd), FSCTL_SET_ZERO_DATA, &z, sizeof z, 0, 0, &r, 0);
}

static int mkdir_w(const char *p, int m)
{
    wchar_t w[MAX_PATH * 2]; (void)m;
    if (w_path(p, w, MAX_PATH * 2) < 0) return -1;
    return CreateDirectoryW(w, 0) ? 0 : w_fail();
}
#define mkdir mkdir_w
static int rmdir_w(const char *p)
{
    wchar_t w[MAX_PATH * 2];
    if (w_path(p, w, MAX_PATH * 2) < 0) return -1;
    return RemoveDirectoryW(w) ? 0 : w_fail();
}
#define rmdir rmdir_w
static int unlink_w(const char *p)
{
    wchar_t w[MAX_PATH * 2];
    if (w_path(p, w, MAX_PATH * 2) < 0) return -1;
    return DeleteFileW(w) ? 0 : w_fail();
}
#define unlink unlink_w
static int rename_w(const char *a, const char *b)
{
    wchar_t wa[MAX_PATH * 2], wb[MAX_PATH * 2];
    DWORD at;
    if (w_path(a, wa, MAX_PATH * 2) < 0 || w_path(b, wb, MAX_PATH * 2) < 0) return -1;
    at = GetFileAttributesW(wa);                         /* a directory: not with REPLACE_EXISTING */
    return MoveFileExW(wa, wb, at != INVALID_FILE_ATTRIBUTES && at & FILE_ATTRIBUTE_DIRECTORY ? 0 : MOVEFILE_REPLACE_EXISTING) ? 0 : w_fail();
}
#define rename rename_w
static int utimes_w(const char *p, const struct timeval *tv)
{
    wchar_t w[MAX_PATH * 2]; HANDLE h; FILETIME a, m; long long t;
    if (w_path(p, w, MAX_PATH * 2) < 0) return -1;
    h = CreateFileW(w, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0);
    if (h == INVALID_HANDLE_VALUE) return w_fail();
    t = (long long)tv[0].tv_sec * 10000000 + 116444736000000000LL; a.dwLowDateTime = t; a.dwHighDateTime = t >> 32;
    t = (long long)tv[1].tv_sec * 10000000 + 116444736000000000LL; m.dwLowDateTime = t; m.dwHighDateTime = t >> 32;
    SetFileTime(h, 0, &a, &m); CloseHandle(h);
    return 0;
}
#define utimes utimes_w
/* the full path with '/', no trailing one but for a drive's root (C:/); 0 — no such */
static char *realpath_w(const char *p, char *o)
{
    wchar_t w[MAX_PATH * 2], f[MAX_PATH * 2]; int n; char *c; struct w_stat s;
    if (w_path(p, w, MAX_PATH * 2) < 0 || !GetFullPathNameW(w, MAX_PATH * 2, f, 0)) return 0;
    n = wcslen(f);
    while (n > 3 && f[n - 1] == '\\') f[--n] = 0;
    w_utf8(f, o, PATH_MAX);
    for (c = o; *c; c++) if (*c == '\\') *c = '/';
    return w_stat(o, &s) < 0 ? 0 : o;
}
#define realpath realpath_w
#define gmtime_r(t, m) (gmtime_s((m), (t)) ? 0 : (m))
#define timegm _mkgmtime
