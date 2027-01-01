#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>

int main(int argc, char **argv) {
    const char *target = (argc > 1) ? argv[1] : "192.168.1.100:0";

    Display *loc = XOpenDisplay(NULL);
    if (!loc) { fprintf(stderr, "Cannot open local DISPLAY\n"); return 1; }
    Display *rem = XOpenDisplay(target);
    if (!rem) { fprintf(stderr, "Cannot connect to remote X11 %s\n", target); return 1; }

    int rw = DisplayWidth(rem, DefaultScreen(rem));
    int rh = DisplayHeight(rem, DefaultScreen(rem));
    int lw = rw / 2, lh = rh / 2;
    printf("Connected! Remote HDMI: %dx%d | Local touchpad window: %dx%d\n", rw, rh, lw, lh);
    printf("Move mouse & type inside this window to control SML-482 HDMI! (Press Pause/Esc+Ctrl to quit)\n");

    int scr = DefaultScreen(loc);
    Window win = XCreateSimpleWindow(loc, RootWindow(loc, scr), 100, 100, lw, lh, 2,
                                     0x5588ff, 0x161822);
    XStoreName(loc, win, "SML-482 HDMI Keyboard + Mouse Control");
    XSelectInput(loc, win, ExposureMask | PointerMotionMask | ButtonMotionMask |
                           ButtonPressMask | ButtonReleaseMask | KeyPressMask | KeyReleaseMask);
    XMapWindow(loc, win);
    GC gc = XCreateGC(loc, win, 0, NULL);
    XSetForeground(loc, gc, 0xa0c0ff);

    while (1) {
        XEvent ev;
        XNextEvent(loc, &ev);
        switch (ev.type) {
        case Expose: {
            const char *m1 = "SML-482 HDMI Mouse & Keyboard Pad";
            const char *m2 = "Move cursor here & type directly!";
            XDrawString(loc, win, gc, 20, lh / 2 - 10, m1, strlen(m1));
            XDrawString(loc, win, gc, 20, lh / 2 + 12, m2, strlen(m2));
            break;
        }
        case MotionNotify: {
            int tx = (ev.xmotion.x * rw) / lw;
            int ty = (ev.xmotion.y * rh) / lh;
            if (tx < 0) tx = 0;
            if (tx >= rw) tx = rw - 1;
            if (ty < 0) ty = 0;
            if (ty >= rh) ty = rh - 1;
            XTestFakeMotionEvent(rem, -1, tx, ty, CurrentTime);
            XFlush(rem);
            break;
        }
        case ButtonPress:
        case ButtonRelease:
            XTestFakeButtonEvent(rem, ev.xbutton.button, ev.type == ButtonPress, CurrentTime);
            XFlush(rem);
            break;
        case KeyPress:
        case KeyRelease: {
            /* Both Xwayland and remote Xorg use standard evdev keycodes */
            XTestFakeKeyEvent(rem, ev.xkey.keycode, ev.type == KeyPress, CurrentTime);
            XFlush(rem);
            break;
        }
        }
    }
    XCloseDisplay(rem);
    XCloseDisplay(loc);
    return 0;
}
