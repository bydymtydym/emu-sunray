/*
 * srwin.h — Win32 (MinGW-w64) for srclient.c: the headers, the sockets as Winsock, and what
 * srclient.c calls of its platform — srwin.c (the window: GDI, native menus; waveOut/waveIn).
 */
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601                   /* Windows 7 and newer */
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <setupapi.h>
#include <commctrl.h>
#include <strings.h>
#include <unistd.h>                           /* getopt */
#include <dirent.h>

/* sockets: the calls srclient.c makes, the same on POSIX (there — read, write, close, errno) */
#define sk_close closesocket
#define sk_read(s, b, n) recv((s), (char *)(b), (n), 0)
#define sk_write(s, b, n) send((s), (const char *)(b), (n), 0)
#define sk_errno WSAGetLastError()
#define SK_INPROGRESS WSAEWOULDBLOCK
#define SK_REFUSED WSAECONNREFUSED
static void sk_nonblock(int s, int on) { u_long v = on; ioctlsocket(s, FIONBIO, &v); }
static const char *sk_strerror(int e);

/* srwin.c */
static void flush_screen(void);
static void cursor(int hx, int hy, int w, int h, const unsigned char *d);
static void img_alloc(void);
static void title(void);
static void paste_begin(void);
static void win_audio_write(const short *lr, int frames);
static int win_mic_open(void);
static void win_mic_close(void);
static int win_sn_lock(void);
static void win_netkey(char *key, int sz, const struct sockaddr_in *srv);
static int win_key_name(const char *name, int *mods);
static void win_menu_dump(int n, int sub, char *o, int sz);
/* srclient.c, after srwin.c: the main loop's parts */
static void net_start(const char *server);
static void tcp_io(void);
static void udp_io(void);
static void tick(double t);
static void dbg_open(const char *path);
static void dbg_io(fd_set *rf);
static void dbg_fds(fd_set *rf);
static int ndq;
