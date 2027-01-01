#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>

#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

static volatile int running = 1;
static void on_sig(int s) { (void)s; running = 0; }

static const char *vs_src =
    "attribute vec3 aPos;\n"
    "attribute vec3 aCol;\n"
    "uniform mat4 uMVP;\n"
    "varying vec3 vCol;\n"
    "void main() {\n"
    "  vCol = aCol;\n"
    "  gl_Position = uMVP * vec4(aPos, 1.0);\n"
    "}\n";

static const char *fs_src =
    "precision mediump float;\n"
    "varying vec3 vCol;\n"
    "void main() {\n"
    "  gl_FragColor = vec4(vCol, 1.0);\n"
    "}\n";

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "Shader error: %s\n", log);
        exit(1);
    }
    return s;
}

static void mat_mul(float *out, const float *a, const float *b) {
    float r[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[k*4+j] * b[i*4+k];
            r[i*4+j] = s;
        }
    memcpy(out, r, sizeof(r));
}

static void mat_persp(float *m, float fovy, float aspect, float zn, float zf) {
    memset(m, 0, 64);
    float f = 1.0f / tanf(fovy * 0.5f);
    m[0] = f / aspect; m[5] = f;
    m[10] = (zf + zn) / (zn - zf); m[11] = -1.0f;
    m[14] = (2.0f * zf * zn) / (zn - zf);
}

static void mat_rot_xy(float *m, float ax, float ay, float tz) {
    float cx = cosf(ax), sx = sinf(ax), cy = cosf(ay), sy = sinf(ay);
    float rx[16] = {1,0,0,0, 0,cx,sx,0, 0,-sx,cx,0, 0,0,0,1};
    float ry[16] = {cy,0,-sy,0, 0,1,0,0, sy,0,cy,0, 0,0,0,1};
    float tr[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,tz,1};
    float tmp[16];
    mat_mul(tmp, ry, rx);
    mat_mul(m, tr, tmp);
}

static const float cube[] = {
    -1,-1, 1, 1.0,0.2,0.2,   1,-1, 1, 1.0,0.5,0.1,   1, 1, 1, 1.0,0.9,0.2,
    -1,-1, 1, 1.0,0.2,0.2,   1, 1, 1, 1.0,0.9,0.2,  -1, 1, 1, 1.0,0.3,0.6,
    -1,-1,-1, 0.1,0.3,1.0,  -1, 1,-1, 0.1,0.8,1.0,   1, 1,-1, 0.3,1.0,0.9,
    -1,-1,-1, 0.1,0.3,1.0,   1, 1,-1, 0.3,1.0,0.9,   1,-1,-1, 0.2,0.5,1.0,
    -1,-1,-1, 0.1,0.8,0.2,  -1,-1, 1, 0.2,1.0,0.4,  -1, 1, 1, 0.6,1.0,0.2,
    -1,-1,-1, 0.1,0.8,0.2,  -1, 1, 1, 0.6,1.0,0.2,  -1, 1,-1, 0.1,0.6,0.5,
     1,-1,-1, 0.7,0.1,0.9,   1, 1,-1, 1.0,0.2,0.8,   1, 1, 1, 1.0,0.5,1.0,
     1,-1,-1, 0.7,0.1,0.9,   1, 1, 1, 1.0,0.5,1.0,   1,-1, 1, 0.5,0.2,1.0,
    -1, 1,-1, 1.0,1.0,0.2,  -1, 1, 1, 1.0,1.0,0.8,   1, 1, 1, 0.8,1.0,0.3,
    -1, 1,-1, 1.0,1.0,0.2,   1, 1, 1, 0.8,1.0,0.3,   1, 1,-1, 1.0,0.8,0.1,
    -1,-1,-1, 0.0,0.5,0.6,   1,-1,-1, 0.1,0.7,0.8,   1,-1, 1, 0.2,0.9,0.7,
    -1,-1,-1, 0.0,0.5,0.6,   1,-1, 1, 0.2,0.9,0.7,  -1,-1, 1, 0.0,0.6,0.5,
};

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    int fbfd = open("/dev/fb0", O_RDWR);
    if (fbfd < 0) { perror("open /dev/fb0"); return 1; }
    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        perror("fb ioctl"); return 1;
    }
    int fb_w = vinfo.xres, fb_h = vinfo.yres, stride = finfo.line_length;
    uint8_t *fbmem = mmap(NULL, finfo.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
    if (fbmem == MAP_FAILED) { perror("mmap /dev/fb0"); return 1; }
    memset(fbmem, 0, finfo.smem_len);

    int rw = (argc > 1) ? atoi(argv[1]) : 480;
    int rh = (argc > 2) ? atoi(argv[2]) : 480;
    if (rw > fb_w) rw = fb_w;
    if (rh > fb_h) rh = fb_h;
    int ox = (fb_w - rw) / 2;
    int oy = (fb_h - rh) / 2;

    int drm_fd = open("/dev/dri/renderD128", O_RDWR);
    if (drm_fd < 0) { perror("open renderD128"); return 1; }
    struct gbm_device *gbm = gbm_create_device(drm_fd);
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_plat =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay edpy = get_plat ? get_plat(EGL_PLATFORM_GBM_MESA, gbm, NULL)
                               : eglGetDisplay((EGLNativeDisplayType)gbm);
    EGLint maj, min;
    eglInitialize(edpy, &maj, &min);
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfg_attr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    EGLConfig cfg; EGLint ncfg = 0;
    eglChooseConfig(edpy, cfg_attr, &cfg, 1, &ncfg);
    const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(edpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);

    printf("HDMI /dev/fb0: %dx%d %dbpp (stride=%d) | Rendering %dx%d on %s\n",
           fb_w, fb_h, vinfo.bits_per_pixel, stride, rw, rh, glGetString(GL_RENDERER));
    fflush(stdout);

    GLuint fbo, tex, rbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, rw, rh, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, rw, rh);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rbo);

    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs); glAttachShader(prog, fs);
    glLinkProgram(prog); glUseProgram(prog);
    GLint aPos = glGetAttribLocation(prog, "aPos");
    GLint aCol = glGetAttribLocation(prog, "aCol");
    GLint uMVP = glGetUniformLocation(prog, "uMVP");

    GLuint vbo;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(cube), cube, GL_STATIC_DRAW);
    glEnableVertexAttribArray(aPos);
    glEnableVertexAttribArray(aCol);
    glVertexAttribPointer(aPos, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)0);
    glVertexAttribPointer(aCol, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)(3 * sizeof(float)));
    glViewport(0, 0, rw, rh);
    glEnable(GL_DEPTH_TEST);

    float proj[16];
    mat_persp(proj, 1.0f, (float)rw / (float)rh, 0.1f, 50.0f);

    uint16_t *rgb565 = malloc(rw * rh * 2);
    double t0 = now_sec();
    int frames = 0;
    float a = 0.0f;
    while (running) {
        float mv[16], mvp[16];
        mat_rot_xy(mv, a * 0.7f, a, -3.8f);
        mat_mul(mvp, proj, mv);

        glClearColor(0.04f, 0.05f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glUniformMatrix4fv(uMVP, 1, GL_FALSE, mvp);
        glDrawArrays(GL_TRIANGLES, 0, 36);
        glReadPixels(0, 0, rw, rh, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, rgb565);

        /* Direct memcpy into /dev/fb0 (flip Y) */
        for (int y = 0; y < rh; y++) {
            memcpy(fbmem + (oy + y) * stride + ox * 2,
                   rgb565 + (rh - 1 - y) * rw,
                   rw * 2);
        }
        a += 0.03f;
        frames++;
        double now = now_sec();
        if (now - t0 >= 1.0) {
            printf("HDMI /dev/fb0 (VC4 V3D 2.1): %.1f FPS\n", frames / (now - t0));
            fflush(stdout);
            frames = 0;
            t0 = now;
        }
    }
    munmap(fbmem, finfo.smem_len);
    close(fbfd);
    return 0;
}
