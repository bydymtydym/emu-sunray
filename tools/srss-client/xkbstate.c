/*
 * xkbstate.c — the keyboard layout of an X display of the server: what the keys Q and F give now.
 * Diagnostics of the layout sync of srclient: a locked screen (xscreensaver grabs the keyboard)
 * does not let Alt+Shift_L reach GKB, the layout of the session stays as it was. Xsun has no XKB:
 * GKB switches layouts by the core keymap (and the Mode_switch modifier) — both are shown.
 *   xkbstate          the keysyms of Q and F, the modifier state and mapping
 * DISPLAY and XAUTHORITY of the session (root: Xsun -auth /var/dt/A:N-...).
 * Build (Solaris 10, Sun C): cc -O -o xkbstate xkbstate.c -I/usr/openwin/include -L/usr/openwin/lib
 *   -R/usr/openwin/lib -lX11
 */
#include <stdio.h>
#include <stdlib.h>
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>

static void key(Display *d, int kc)
{
    int n, i; KeySym *k = XGetKeyboardMapping(d, kc, 1, &n);
    printf("keycode %d:", kc);
    for (i = 0; i < n; i++) { const char *s = XKeysymToString(k[i]); printf(" %s", s ? s : "-"); }
    printf("\n");
    XFree(k);
}
int main(int argc, char **argv)
{
    Display *d = XOpenDisplay(0); int mn, mx, kc, i, j, op, ev, er, maj = 1, mi = 0;
    XModifierKeymap *mm; Window r, c; int rx, ry, wx, wy; unsigned m;
    (void)argc; (void)argv;
    if (!d) { fprintf(stderr, "xkbstate: cannot open display\n"); return 1; }
    printf("XKB: %s\n", XkbQueryExtension(d, &op, &ev, &er, &maj, &mi) ? "yes" : "no");
    XDisplayKeycodes(d, &mn, &mx);
    for (kc = mn; kc <= mx; kc++) {
        int n; KeySym *k = XGetKeyboardMapping(d, kc, 1, &n);
        for (i = 0; i < n; i++)
            if (k[i] == XK_q || k[i] == XK_Q || k[i] == XK_f || k[i] == XK_F || k[i] == XK_Cyrillic_shorti ||
                k[i] == XK_Cyrillic_a) { key(d, kc); break; }
        XFree(k);
    }
    mm = XGetModifierMapping(d);
    for (i = 0; i < 8; i++) {
        printf("mod%d:", i);
        for (j = 0; j < mm->max_keypermod; j++) {
            KeyCode k = mm->modifiermap[i * mm->max_keypermod + j];
            if (k) { const char *s = XKeysymToString(XKeycodeToKeysym(d, k, 0)); printf(" %s", s ? s : "?"); }
        }
        printf("\n");
    }
    XQueryPointer(d, DefaultRootWindow(d), &r, &c, &rx, &ry, &wx, &wy, &m);
    printf("modifier state now: 0x%x\n", m);
    return 0;
}
