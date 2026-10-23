/*
 * srcopy.c — copy text from a Sun Ray session to the software client's local clipboard (srclient):
 * the SRSS protocol has no clipboard, so the text is shown for a moment as pixels of a small
 * window (the client draws lossless pixels and decodes them). Text: stdin, if it is not a terminal
 * ("command | srcopy"), else the PRIMARY selection (-c: CLIPBOARD). At most what fits the screen
 * (1280x900: about 315 KB); not while the screen is locked (the lock window covers it).
 *   Solaris 10: cc -O -o srcopy srcopy.c -I/usr/openwin/include -L/usr/openwin/lib \
 *               -R/usr/openwin/lib -lX11
 *   Linux:      cc -O2 -o srcopy srcopy.c -lX11
 * Image (pixels as R,G,B bytes, row by row, WIDTH pixels per row): "SRC" "LIP" (magic), length
 * (24 bit), sum of the bytes (24 bit), then the bytes, 3 per pixel.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>

#define WIDTH 128
#define MAXLEN (1 << 20)

static unsigned long pix(XImage *im, int r, int g, int b)
{
    unsigned long p = 0, m; int s;
    for (m = im->red_mask, s = 0; m && !(m & 1); m >>= 1) s++;
    p |= (unsigned long)r << s & im->red_mask;
    for (m = im->green_mask, s = 0; m && !(m & 1); m >>= 1) s++;
    p |= (unsigned long)g << s & im->green_mask;
    for (m = im->blue_mask, s = 0; m && !(m & 1); m >>= 1) s++;
    p |= (unsigned long)b << s & im->blue_mask;
    return p;
}

/* the text of a selection (UTF8_STRING, else STRING) */
static unsigned char *selection(Display *d, Window w, Atom sel, unsigned long *n)
{
    Atom types[2], prop = XInternAtom(d, "SRCOPY", False), ty; int i, fmt;
    unsigned long rest; unsigned char *data = 0; XEvent e;
    types[0] = XInternAtom(d, "UTF8_STRING", False); types[1] = XA_STRING;
    for (i = 0; i < 2; i++) {
        XConvertSelection(d, sel, types[i], prop, w, CurrentTime);
        for (;;) { XNextEvent(d, &e); if (e.type == SelectionNotify) break; }
        if (e.xselection.property == None) continue;
        if (XGetWindowProperty(d, w, prop, 0, MAXLEN / 4, True, AnyPropertyType, &ty, &fmt, n,
                               &rest, &data) == Success && data && fmt == 8) return data;
    }
    *n = 0; return 0;
}

int main(int argc, char **argv)
{
    Display *d; Window w; XImage *im; GC gc; XSetWindowAttributes wa; XEvent e;
    unsigned char *t = 0, hdr[12]; unsigned long n = 0, sum = 0, i;
    int scr, h, x, y, k, clip = argc > 1 && !strcmp(argv[1], "-c");
    Visual *vis; int depth;

    if (!(d = XOpenDisplay(0))) { fprintf(stderr, "srcopy: cannot open display\n"); return 1; }
    scr = DefaultScreen(d); vis = DefaultVisual(d, scr); depth = DefaultDepth(d, scr);
    wa.override_redirect = True; wa.background_pixel = BlackPixel(d, scr);
    wa.event_mask = ExposureMask | PropertyChangeMask;
    w = XCreateWindow(d, RootWindow(d, scr), 0, 0, WIDTH, 1, 0, depth, InputOutput, vis,
                      CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
    if (!isatty(0)) {
        t = malloc(MAXLEN);
        while (n < MAXLEN && (k = read(0, t + n, MAXLEN - n)) > 0) n += k;
    } else
        t = selection(d, w, clip ? XInternAtom(d, "CLIPBOARD", False) : XA_PRIMARY, &n);
    if (!t || !n) { fprintf(stderr, "srcopy: nothing to copy\n"); return 1; }
    if (n >= (1 << 24)) n = (1 << 24) - 1;
    for (i = 0; i < n; i++) sum += t[i];
    memcpy(hdr, "SRCLIP", 6);
    hdr[6] = n >> 16; hdr[7] = n >> 8; hdr[8] = n;
    hdr[9] = sum >> 16 & 0xff; hdr[10] = sum >> 8 & 0xff; hdr[11] = sum & 0xff;
    h = (int)((12 + n + 3 * WIDTH - 1) / (3 * WIDTH));
    /* the whole window on the screen, clear of the Trusted Extensions stripe and the panel: else the
       client never sees all of it */
    if (h > DisplayHeight(d, scr) - 80) {
        fprintf(stderr, "srcopy: %lu bytes do not fit the screen: at most %lu\n", n,
                (unsigned long)(DisplayHeight(d, scr) - 80) * 3 * WIDTH - 12);
        return 1;
    }
    /* in the middle of the screen: at 0,0 the Trusted Extensions stripe covers it (no Expose) */
    XMoveResizeWindow(d, w, (DisplayWidth(d, scr) - WIDTH) / 2, (DisplayHeight(d, scr) - h) / 2, WIDTH, h);
    im = XCreateImage(d, vis, depth, ZPixmap, 0, calloc(WIDTH * h, 4), WIDTH, h, 32, 0);
    for (i = 0; i < (unsigned long)WIDTH * h; i++) {
        unsigned char c[3]; unsigned long j;
        for (k = 0; k < 3; k++) {
            j = i * 3 + k;
            c[k] = j < 12 ? hdr[j] : j - 12 < n ? t[j - 12] : 0;
        }
        x = (int)(i % WIDTH); y = (int)(i / WIDTH);
        XPutPixel(im, x, y, pix(im, c[0], c[1], c[2]));
    }
    gc = XCreateGC(d, w, 0, 0);
    XMapRaised(d, w);
    for (k = 0; k < 100; k++) {          /* Expose, at most 1 s */
        if (XCheckTypedWindowEvent(d, w, Expose, &e)) break;
        usleep(10000);
    }
    XPutImage(d, w, gc, im, 0, 0, 0, 0, WIDTH, h);
    XSync(d, False);
    sleep(2);                         /* the client sees it and takes the text */
    XDestroyWindow(d, w); XCloseDisplay(d);
    fprintf(stderr, "srcopy: %lu bytes\n", n);
    return 0;
}
