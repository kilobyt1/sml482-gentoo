/* Broadcom BCM7231 hardware IR receiver (KBD1 @ 0x104088c0) reader via /dev/mem.
 * Works on Linux 3.3.8 without any kernel IR driver (CFE pre-initializes KBD1).
 *
 * Build: gcc -O2 ir_watch.c -o /usr/local/bin/ir_watch
 * Usage: /usr/local/bin/ir_watch
 */
#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void) {
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    volatile uint32_t *base = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x10408000);
    if (base == MAP_FAILED) { perror("mmap"); return 1; }

    volatile uint32_t *kbd = base + (0x8c0 / 4);
    kbd[0] = 0; /* clear latched status */

    printf("Press buttons on your IR remote (Ctrl+C to stop)...\n");
    fflush(stdout);

    while (1) {
        uint32_t st = kbd[0];
        if (st & 0x01) {
            uint32_t code = kbd[4];  /* +0x10 KBD1_DATA0 */
            uint32_t bits = kbd[15]; /* +0x3c KBD1_STATUS2 */
            printf("IR CODE: 0x%08x  (status=0x%02x bits=%u)\n", code, st, bits & 0x7f);
            fflush(stdout);
            kbd[0] = 0;
        }
        usleep(15000);
    }
    return 0;
}
