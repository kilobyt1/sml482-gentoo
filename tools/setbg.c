/* Minimal X11 root-window wallpaper setter for raw 1024x768 BGRA images.
 * Build: gcc -O2 setbg.c -o /usr/local/bin/setbg -lX11
 * Convert image on PC:
 *   ffmpeg -i input.jpg -vf "scale=1024:768:force_original_aspect_ratio=increase,crop=1024:768" -f rawvideo -pix_fmt bgra wallpaper.bgra
 */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s wallpaper.bgra\n", argv[0]);
        return 1;
    }
    const int W = 1024, H = 768;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("fopen"); return 1; }
    char *buf = malloc((size_t)W * H * 4);
    if (!buf || fread(buf, 1, (size_t)W * H * 4, f) != (size_t)W * H * 4) {
        fprintf(stderr, "Failed to read %dx%d BGRA image\n", W, H);
        return 1;
    }
    fclose(f);
    Display *d = XOpenDisplay(NULL);
    if (!d) { fprintf(stderr, "XOpenDisplay failed\n"); return 1; }
    int s = DefaultScreen(d);
    Window root = RootWindow(d, s);
    Visual *vis = DefaultVisual(d, s);
    int depth = DefaultDepth(d, s);
    Pixmap pm = XCreatePixmap(d, root, W, H, depth);
    GC gc = XCreateGC(d, pm, 0, NULL);
    XImage *img = XCreateImage(d, vis, depth, ZPixmap, 0, buf, W, H, 32, 0);
    XPutImage(d, pm, gc, img, 0, 0, 0, 0, W, H);
    XSetWindowBackgroundPixmap(d, root, pm);
    XClearWindow(d, root);
    XSetCloseDownMode(d, RetainPermanent);
    XFlush(d);
    XSync(d, False);
    return 0;
}
