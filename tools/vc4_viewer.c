#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

static int recv_all(int fd, void *buf, size_t len) {
    uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = recv(fd, p, len, 0);
        if (n <= 0) return -1;
        p += n; len -= n;
    }
    return 0;
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    const char *host = (argc > 1) ? argv[1] : "192.168.1.100";
    int port = (argc > 2) ? atoi(argv[2]) : 5950;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port) };
    inet_pton(AF_INET, host, &addr.sin_addr);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) { perror("connect"); return 1; }

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "XOpenDisplay failed\n"); return 1; }
    int scr = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 100, 100, 400, 400, 1, 0, 0);
    XStoreName(dpy, win, "SML-482 VideoCore IV RLE16 Stream");
    XSelectInput(dpy, win, KeyPressMask | ExposureMask);
    XMapWindow(dpy, win);
    GC gc = XCreateGC(dpy, win, 0, NULL);

    uint32_t *fb = calloc(400 * 400, 4);
    uint16_t *comp = malloc(400 * 400 * 4 + 4096);
    XImage *img = XCreateImage(dpy, DefaultVisual(dpy, scr), DefaultDepth(dpy, scr),
                               ZPixmap, 0, (char*)fb, 400, 400, 32, 400 * 4);

    double t0 = now_sec();
    int frames = 0;
    size_t bytes = 0;
    while (1) {
        while (XPending(dpy)) {
            XEvent ev; XNextEvent(dpy, &ev);
            if (ev.type == KeyPress) goto done;
        }
        uint32_t hdr[3];
        if (recv_all(fd, hdr, sizeof(hdr)) < 0) break;
        if (hdr[0] != 0x34435653) { fprintf(stderr, "Bad magic 0x%x\n", hdr[0]); break; }
        uint32_t w = hdr[1] >> 16, h = hdr[1] & 0xffff, clen = hdr[2];
        if (w != 400 || h != 400 || clen > 400 * 400 * 4 + 4096) break;
        if (recv_all(fd, comp, clen) < 0) break;
        bytes += clen + 12;

        /* Decode RLE16 -> BGRX32 */
        size_t nwords = clen / 2, pos = 0, out = 0, total = w * h;
        while (pos < nwords && out < total) {
            uint16_t tag = comp[pos++];
            if (tag & 0x8000) {
                size_t cnt = tag & 0x7fff;
                uint16_t p = comp[pos++];
                uint32_t r = ((p >> 11) & 31) * 255 / 31;
                uint32_t g = ((p >> 5) & 63) * 255 / 63;
                uint32_t b = (p & 31) * 255 / 31;
                uint32_t px = (r << 16) | (g << 8) | b;
                while (cnt-- && out < total) fb[out++] = px;
            } else {
                size_t cnt = tag;
                while (cnt-- && pos < nwords && out < total) {
                    uint16_t p = comp[pos++];
                    uint32_t r = ((p >> 11) & 31) * 255 / 31;
                    uint32_t g = ((p >> 5) & 63) * 255 / 63;
                    uint32_t b = (p & 31) * 255 / 31;
                    fb[out++] = (r << 16) | (g << 8) | b;
                }
            }
        }
        XPutImage(dpy, win, gc, img, 0, 0, 0, 0, 400, 400);
        XFlush(dpy);
        frames++;
        double now = now_sec();
        if (now - t0 >= 1.0) {
            double dt = now - t0;
            char title[160];
            snprintf(title, sizeof(title), "SML-482 VideoCore IV Stream - %.1f FPS (%.0f KB/f, %.1f Mbps)",
                     frames / dt, (bytes / (double)frames) / 1024.0, (bytes * 8.0 / dt) / 1e6);
            XStoreName(dpy, win, title);
            printf("%s\n", title); fflush(stdout);
            frames = 0; bytes = 0; t0 = now;
        }
    }
done:
    close(fd);
    XCloseDisplay(dpy);
    return 0;
}
