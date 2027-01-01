#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

static volatile uint32_t *map_page(int fd, off_t phys, size_t len) {
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, phys);
    if (p == MAP_FAILED) {
        perror("mmap");
        exit(1);
    }
    return (volatile uint32_t *)p;
}

static inline uint32_t rd(volatile uint32_t *base, uint32_t off) {
    return base[off >> 2];
}

static inline void wr(volatile uint32_t *base, uint32_t off, uint32_t val) {
    base[off >> 2] = val;
    __sync_synchronize();
}

static inline void upd(volatile uint32_t *base, uint32_t off, uint32_t clr, uint32_t set) {
    uint32_t v = rd(base, off);
    v = (v & ~clr) | set;
    wr(base, off, v);
}

int main(void) {
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) {
        perror("open /dev/mem");
        return 1;
    }

    /* Map CLKGEN at 0x10420000 (4KB) */
    volatile uint32_t *clk = map_page(fd, 0x10420000, 0x1000);
    /* Map V3D at 0x10450000 (32KB: 0x10451000 V3D core, 0x10454000 GR_BRIDGE) */
    volatile uint32_t *v3d = map_page(fd, 0x10450000, 0x8000);

    printf("BEFORE wake:\n");
    printf("  CLK+0x054 = 0x%08x\n", rd(clk, 0x054));
    printf("  CLK+0x068 = 0x%08x (PLL_AVD status)\n", rd(clk, 0x068));
    printf("  CLK+0x074 = 0x%08x\n", rd(clk, 0x074));
    printf("  CLK+0x078 = 0x%08x\n", rd(clk, 0x078));
    printf("  CLK+0x218 = 0x%08x (GFX_108M)\n", rd(clk, 0x218));
    printf("  CLK+0x220 = 0x%08x (V3D)\n", rd(clk, 0x220));
    printf("  CLK+0x230 = 0x%08x (GFX_SRAM)\n", rd(clk, 0x230));

    /* 1. HW_PLL_AVD */
    upd(clk, 0x074, 1, 0);
    upd(clk, 0x078, 3, 0);
    int locked = 0;
    for (int i = 0; i < 50; i++) {
        usleep(10);
        if (rd(clk, 0x068) & 1) { locked = 1; break; }
    }
    printf("PLL_AVD locked: %d (status=0x%08x)\n", locked, rd(clk, 0x068));

    /* 2. HW_PLL_AVD_CH3 */
    upd(clk, 0x054, 1, 0);

    /* 3. HW_GFX_108M */
    upd(clk, 0x218, 1, 1);

    /* 4. HW_GFX_SRAM */
    upd(clk, 0x230, 3, 2);
    usleep(10);
    upd(clk, 0x230, 3, 0);
    usleep(10);

    /* 5. HW_V3D */
    upd(clk, 0x220, 1, 1);
    upd(clk, 0x220, 2, 2);
    upd(clk, 0x054, 1, 0);
    usleep(100);

    printf("AFTER CLKGEN wake:\n");
    printf("  CLK+0x054 = 0x%08x\n", rd(clk, 0x054));
    printf("  CLK+0x218 = 0x%08x\n", rd(clk, 0x218));
    printf("  CLK+0x220 = 0x%08x\n", rd(clk, 0x220));
    printf("  CLK+0x230 = 0x%08x\n", rd(clk, 0x230));
    fflush(stdout);

    /* 6. V3D_GR_BRIDGE SW_INIT reset */
    printf("Resetting V3D_GR_BRIDGE (0x10454008)...\n");
    fflush(stdout);
    wr(v3d, 0x4008, 1);
    usleep(10);
    wr(v3d, 0x4008, 0);
    usleep(100);

    /* 7. Read V3D IDENT registers! */
    uint32_t id0 = rd(v3d, 0x1000);
    uint32_t id1 = rd(v3d, 0x1004);
    uint32_t id2 = rd(v3d, 0x1008);
    uint32_t rev = rd(v3d, 0x4000);

    printf("\n=== V3D HARDWARE IDENTITY ===\n");
    printf("  GR_BRIDGE_REV (0x10454000) = 0x%08x\n", rev);
    printf("  V3D_IDENT0    (0x10451000) = 0x%08x ('%c%c%c' tech=%u)\n",
           id0, id0 & 0xff, (id0 >> 8) & 0xff, (id0 >> 16) & 0xff, (id0 >> 24) & 0xff);
    printf("  V3D_IDENT1    (0x10451004) = 0x%08x\n", id1);
    printf("    Rev=%u, Slices=%u, QPUs/slice=%u, TMUs/slice=%u, Semaphores=%u, HDRT=%u, VPMSZ=%u KB\n",
           id1 & 0xf,
           (id1 >> 4) & 0xf,
           (id1 >> 8) & 0xf,
           (id1 >> 12) & 0xf,
           (id1 >> 16) & 0xff,
           (id1 >> 24) & 0xf,
           ((id1 >> 28) & 0xf) ? ((id1 >> 28) & 0xf) : 16);
    printf("  V3D_IDENT2    (0x10451008) = 0x%08x\n", id2);

    return 0;
}
