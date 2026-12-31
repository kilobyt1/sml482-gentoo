/* Broadcom BCM7231 IR remote -> X11 keyboard daemon (via /dev/mem + XTest).
 * Maps NEC IR remote buttons to X11 keys with hold-to-repeat support.
 *
 * Build: gcc -O2 ir2x11.c -o /usr/local/bin/ir2x11 -lX11 -lXtst
 * Usage: DISPLAY=:0 /usr/local/bin/ir2x11 &
 *
 * Use ir_watch first to discover the 32-bit hex codes for your own remote.
 */
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    uint32_t code;
    KeySym ks;
    const char *name;
} map_t;

/* Example mapping for a standard NEC STB remote (adjust using ir_watch) */
static const map_t MAP[] = {
    { 0xf40bfd00, XK_Up,     "UP"     },
    { 0xf00ffd00, XK_Down,   "DOWN"   },
    { 0xb649fd00, XK_Left,   "LEFT"   },
    { 0xb54afd00, XK_Right,  "RIGHT"  },
    { 0xe916fd00, XK_z,      "A (z)"  },
    { 0xe817fd00, XK_x,      "B (x)"  },
    { 0xe11efd00, XK_Return, "START"  },
    { 0xe01ffd00, XK_Tab,    "SELECT" },
};
#define NMAP (sizeof(MAP) / sizeof(MAP[0]))

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(void) {
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    volatile uint32_t *base = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x10408000);
    if (base == MAP_FAILED) { perror("mmap"); return 1; }

    volatile uint32_t *kbd = base + (0x8c0 / 4);
    kbd[0] = 0;

    Display *d = XOpenDisplay(NULL);
    if (!d) { fprintf(stderr, "Cannot open X display\n"); return 1; }

    KeyCode held_kc = 0;
    double last_seen = 0;

    while (1) {
        double now = now_sec();
        uint32_t st = kbd[0];
        if (st & 0x01) {
            uint32_t code = kbd[4];
            kbd[0] = 0;
            KeyCode kc = 0;
            for (size_t i = 0; i < NMAP; i++) {
                if (MAP[i].code == code) {
                    kc = XKeysymToKeycode(d, MAP[i].ks);
                    break;
                }
            }
            if (kc) {
                if (held_kc && held_kc != kc) {
                    XTestFakeKeyEvent(d, held_kc, False, CurrentTime);
                }
                if (held_kc != kc) {
                    XTestFakeKeyEvent(d, kc, True, CurrentTime);
                    XFlush(d);
                    held_kc = kc;
                }
                last_seen = now;
            }
        } else if (held_kc && (now - last_seen) > 0.22) {
            XTestFakeKeyEvent(d, held_kc, False, CurrentTime);
            XFlush(d);
            held_kc = 0;
        }
        usleep(10000);
    }
    return 0;
}
