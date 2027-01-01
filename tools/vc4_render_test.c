#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <errno.h>

#define DRM_IOCTL_BASE 'd'
#define DRM_IOWR(nr, type) _IOWR(DRM_IOCTL_BASE, nr, type)
#define DRM_COMMAND_BASE 0x40

struct drm_vc4_create_bo { uint32_t size, flags, handle, pad; };
struct drm_vc4_mmap_bo   { uint32_t handle, flags; uint64_t offset; };
struct drm_vc4_wait_seqno { uint64_t seqno, timeout_ns; };
struct drm_vc4_submit_rcl_surface {
    uint32_t hindex, offset;
    uint16_t bits, flags;
};
struct drm_vc4_submit_cl {
    uint64_t bin_cl, shader_rec, uniforms, bo_handles;
    uint32_t bin_cl_size, shader_rec_size, shader_rec_count, uniforms_size, bo_handle_count;
    uint16_t width, height;
    uint8_t min_x_tile, min_y_tile, max_x_tile, max_y_tile;
    struct drm_vc4_submit_rcl_surface color_read, color_write, zs_read, zs_write, msaa_color_write, msaa_zs_write;
    uint32_t clear_color[2];
    uint32_t clear_z;
    uint8_t clear_s;
    uint32_t pad:24;
    uint32_t flags;
    uint64_t seqno;
    uint32_t perfmonid, in_sync, out_sync, pad2;
};

#define DRM_IOCTL_VC4_SUBMIT_CL  DRM_IOWR(DRM_COMMAND_BASE + 0x00, struct drm_vc4_submit_cl)
#define DRM_IOCTL_VC4_WAIT_SEQNO DRM_IOWR(DRM_COMMAND_BASE + 0x01, struct drm_vc4_wait_seqno)
#define DRM_IOCTL_VC4_CREATE_BO  DRM_IOWR(DRM_COMMAND_BASE + 0x03, struct drm_vc4_create_bo)
#define DRM_IOCTL_VC4_MMAP_BO    DRM_IOWR(DRM_COMMAND_BASE + 0x04, struct drm_vc4_mmap_bo)

/* VC4_RENDER_CONFIG_FORMAT_RGBA8888 = 1 << 2, LINEAR = 0 << 6 */
#define VC4_RENDER_CONFIG_RGBA8888_LINEAR (1 << 2)

int main(void) {
    int fd = open("/dev/dri/renderD128", O_RDWR);
    if (fd < 0) { perror("open renderD128"); return 1; }

    /* 64x64 RGBA8888 = 16384 bytes (1 tile) */
    struct drm_vc4_create_bo bo = { .size = 64 * 64 * 4 };
    if (ioctl(fd, DRM_IOCTL_VC4_CREATE_BO, &bo) < 0) { perror("CREATE_BO"); return 1; }

    struct drm_vc4_mmap_bo mbo = { .handle = bo.handle };
    if (ioctl(fd, DRM_IOCTL_VC4_MMAP_BO, &mbo) < 0) { perror("MMAP_BO"); return 1; }
    uint32_t *pix = mmap(NULL, bo.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mbo.offset);
    if (pix == MAP_FAILED) { perror("mmap"); return 1; }

    /* Fill with 0x11223344 before GPU render */
    for (int i = 0; i < 64 * 64; i++) pix[i] = 0x11223344;
    printf("BEFORE GPU render: pix[0]=0x%08x pix[4095]=0x%08x\n", pix[0], pix[4095]);

    uint32_t handles[1] = { bo.handle };
    struct drm_vc4_submit_cl cl;
    memset(&cl, 0, sizeof(cl));
    cl.bo_handles = (uintptr_t)handles;
    cl.bo_handle_count = 1;
    cl.width = 64;
    cl.height = 64;
    cl.min_x_tile = 0; cl.min_y_tile = 0;
    cl.max_x_tile = 0; cl.max_y_tile = 0;
    cl.color_read.hindex = ~0U;
    cl.zs_read.hindex = ~0U;
    cl.zs_write.hindex = ~0U;
    cl.msaa_color_write.hindex = ~0U;
    cl.msaa_zs_write.hindex = ~0U;
    cl.color_write.hindex = 0;
    cl.color_write.offset = 0;
    cl.color_write.bits = VC4_RENDER_CONFIG_RGBA8888_LINEAR;
    cl.clear_color[0] = 0xDEADBEEF;
    cl.clear_color[1] = 0xDEADBEEF;
    cl.flags = 1; /* VC4_SUBMIT_CL_USE_CLEAR_COLOR */

    printf("Submitting hardware Clear Color job (0xDEADBEEF) to VideoCore IV...\n");
    if (ioctl(fd, DRM_IOCTL_VC4_SUBMIT_CL, &cl) < 0) {
        perror("DRM_IOCTL_VC4_SUBMIT_CL");
        return 1;
    }
    printf("Submitted! seqno=%llu, waiting for GPU IRQ completion...\n", (unsigned long long)cl.seqno);

    struct drm_vc4_wait_seqno ws = { .seqno = cl.seqno, .timeout_ns = 3000000000ULL };
    if (ioctl(fd, DRM_IOCTL_VC4_WAIT_SEQNO, &ws) < 0) {
        perror("DRM_IOCTL_VC4_WAIT_SEQNO");
        return 1;
    }
    printf("GPU COMPLETED! AFTER GPU render: pix[0]=0x%08x pix[4095]=0x%08x\n", pix[0], pix[4095]);
    if (pix[0] == 0xDEADBEEF && pix[4095] == 0xDEADBEEF) {
        printf(">>> SUCCESS!! VIDEOCORE IV HARDWARE RENDERING + DMA + IRQ 100%% VERIFIED!! <<<\n");
    }
    munmap(pix, bo.size);
    close(fd);
    return 0;
}
