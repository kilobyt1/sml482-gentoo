#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <errno.h>

/* Minimal DRM + VC4 ioctl structs matching Linux 7.4 uapi */
struct drm_version {
    int version_major;
    int version_minor;
    int version_patchlevel;
    size_t name_len;
    char *name;
    size_t date_len;
    char *date;
    size_t desc_len;
    char *desc;
};

struct drm_vc4_get_param {
    uint32_t param;
    uint32_t pad;
    uint64_t value;
};

struct drm_vc4_create_bo {
    uint32_t size;
    uint32_t flags;
    uint32_t handle;
    uint32_t pad;
};

struct drm_vc4_mmap_bo {
    uint32_t handle;
    uint32_t flags;
    uint64_t offset;
};

#define DRM_IOCTL_BASE 'd'
#define DRM_IOWR(nr, type) _IOWR(DRM_IOCTL_BASE, nr, type)
#define DRM_IOCTL_VERSION DRM_IOWR(0x00, struct drm_version)
#define DRM_COMMAND_BASE 0x40
#define DRM_IOCTL_VC4_CREATE_BO DRM_IOWR(DRM_COMMAND_BASE + 0x03, struct drm_vc4_create_bo)
#define DRM_IOCTL_VC4_MMAP_BO   DRM_IOWR(DRM_COMMAND_BASE + 0x04, struct drm_vc4_mmap_bo)
#define DRM_IOCTL_VC4_GET_PARAM DRM_IOWR(DRM_COMMAND_BASE + 0x07, struct drm_vc4_get_param)

static uint64_t get_param(int fd, uint32_t p) {
    struct drm_vc4_get_param gp = { .param = p };
    if (ioctl(fd, DRM_IOCTL_VC4_GET_PARAM, &gp) < 0) {
        printf("  param %u: ERR %d (%s)\n", p, errno, strerror(errno));
        return 0;
    }
    return gp.value;
}

int main(void) {
    int fd = open("/dev/dri/renderD128", O_RDWR);
    if (fd < 0) { perror("open /dev/dri/renderD128"); return 1; }

    char name[64] = {0}, date[64] = {0}, desc[128] = {0};
    struct drm_version v = {
        .name_len = sizeof(name) - 1, .name = name,
        .date_len = sizeof(date) - 1, .date = date,
        .desc_len = sizeof(desc) - 1, .desc = desc,
    };
    if (ioctl(fd, DRM_IOCTL_VERSION, &v) < 0) { perror("DRM_IOCTL_VERSION"); return 1; }
    printf("DRM Driver: %s %d.%d.%d (%s)\n", v.name, v.version_major, v.version_minor, v.version_patchlevel, v.desc);

    printf("VC4 Params:\n");
    printf("  V3D_IDENT0         = 0x%08llx\n", (unsigned long long)get_param(fd, 0));
    printf("  V3D_IDENT1         = 0x%08llx\n", (unsigned long long)get_param(fd, 1));
    printf("  V3D_IDENT2         = 0x%08llx\n", (unsigned long long)get_param(fd, 2));
    printf("  SUPPORTS_BRANCHES  = %llu\n", (unsigned long long)get_param(fd, 3));
    printf("  SUPPORTS_ETC1      = %llu\n", (unsigned long long)get_param(fd, 4));
    printf("  SUPPORTS_THREAD_FS = %llu\n", (unsigned long long)get_param(fd, 5));
    printf("  SUPPORTS_FIXED_RCL = %llu\n", (unsigned long long)get_param(fd, 6));
    printf("  SUPPORTS_MADVISE   = %llu\n", (unsigned long long)get_param(fd, 7));

    /* Test CMA BO allocation + mmap */
    struct drm_vc4_create_bo bo = { .size = 64 * 1024 };
    if (ioctl(fd, DRM_IOCTL_VC4_CREATE_BO, &bo) < 0) {
        perror("DRM_IOCTL_VC4_CREATE_BO");
        return 1;
    }
    printf("Allocated 64KB GPU BO: handle=%u\n", bo.handle);

    struct drm_vc4_mmap_bo mbo = { .handle = bo.handle };
    if (ioctl(fd, DRM_IOCTL_VC4_MMAP_BO, &mbo) < 0) {
        perror("DRM_IOCTL_VC4_MMAP_BO");
        return 1;
    }
    void *ptr = mmap(NULL, bo.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mbo.offset);
    if (ptr == MAP_FAILED) {
        perror("mmap GPU BO");
        return 1;
    }
    memset(ptr, 0x5A, 4096);
    printf("Mapped & wrote GPU BO at %p -> first byte 0x%02x (OK!)\n", ptr, ((uint8_t*)ptr)[0]);
    munmap(ptr, bo.size);
    close(fd);
    return 0;
}
