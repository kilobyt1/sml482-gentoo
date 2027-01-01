#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>

#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#define W 400
#define H 400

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

/* 3D cube vertices: x, y, z, r, g, b */
static const float cube[] = {
    /* Front (red/orange) */
    -1,-1, 1, 1.0,0.2,0.2,   1,-1, 1, 1.0,0.5,0.1,   1, 1, 1, 1.0,0.9,0.2,
    -1,-1, 1, 1.0,0.2,0.2,   1, 1, 1, 1.0,0.9,0.2,  -1, 1, 1, 1.0,0.3,0.6,
    /* Back (blue/cyan) */
    -1,-1,-1, 0.1,0.3,1.0,  -1, 1,-1, 0.1,0.8,1.0,   1, 1,-1, 0.3,1.0,0.9,
    -1,-1,-1, 0.1,0.3,1.0,   1, 1,-1, 0.3,1.0,0.9,   1,-1,-1, 0.2,0.5,1.0,
    /* Left (green) */
    -1,-1,-1, 0.1,0.8,0.2,  -1,-1, 1, 0.2,1.0,0.4,  -1, 1, 1, 0.6,1.0,0.2,
    -1,-1,-1, 0.1,0.8,0.2,  -1, 1, 1, 0.6,1.0,0.2,  -1, 1,-1, 0.1,0.6,0.5,
    /* Right (purple/magenta) */
     1,-1,-1, 0.7,0.1,0.9,   1, 1,-1, 1.0,0.2,0.8,   1, 1, 1, 1.0,0.5,1.0,
     1,-1,-1, 0.7,0.1,0.9,   1, 1, 1, 1.0,0.5,1.0,   1,-1, 1, 0.5,0.2,1.0,
    /* Top (yellow/white) */
    -1, 1,-1, 1.0,1.0,0.2,  -1, 1, 1, 1.0,1.0,0.8,   1, 1, 1, 0.8,1.0,0.3,
    -1, 1,-1, 1.0,1.0,0.2,   1, 1, 1, 0.8,1.0,0.3,   1, 1,-1, 1.0,0.8,0.1,
    /* Bottom (teal) */
    -1,-1,-1, 0.0,0.5,0.6,   1,-1,-1, 0.1,0.7,0.8,   1,-1, 1, 0.2,0.9,0.7,
    -1,-1,-1, 0.0,0.5,0.6,   1,-1, 1, 0.2,0.9,0.7,  -1,-1, 1, 0.0,0.6,0.5,
};

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    int headless = (argc > 1 && strcmp(argv[1], "--bench") == 0);

    int drm_fd = open("/dev/dri/renderD128", O_RDWR);
    if (drm_fd < 0) { perror("open /dev/dri/renderD128"); return 1; }

    struct gbm_device *gbm = gbm_create_device(drm_fd);
    if (!gbm) { fprintf(stderr, "gbm_create_device failed\n"); return 1; }

    PFNEGLGETPLATFORMDISPLAYEXTPROC get_plat_dpy =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay edpy = get_plat_dpy
        ? get_plat_dpy(EGL_PLATFORM_GBM_MESA, gbm, NULL)
        : eglGetDisplay((EGLNativeDisplayType)gbm);
    if (edpy == EGL_NO_DISPLAY) { fprintf(stderr, "eglGetDisplay failed\n"); return 1; }

    EGLint maj, min;
    if (!eglInitialize(edpy, &maj, &min)) { fprintf(stderr, "eglInitialize failed\n"); return 1; }
    eglBindAPI(EGL_OPENGL_ES_API);

    const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_NONE
    };
    EGLConfig cfg; EGLint ncfg = 0;
    if (!eglChooseConfig(edpy, cfg_attr, &cfg, 1, &ncfg) || ncfg < 1) {
        /* Try surfaceless config */
        const EGLint cfg2[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_NONE
        };
        eglChooseConfig(edpy, cfg2, &cfg, 1, &ncfg);
    }

    const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(edpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (ctx == EGL_NO_CONTEXT) { fprintf(stderr, "eglCreateContext failed (0x%x)\n", eglGetError()); return 1; }

    if (!eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
        fprintf(stderr, "eglMakeCurrent(surfaceless) failed (0x%x)\n", eglGetError());
        return 1;
    }

    printf("=== OpenGL ES 2.0 on SmartLabs SML-482 ===\n");
    printf("  EGL Version : %d.%d\n", maj, min);
    printf("  GL_VENDOR   : %s\n", glGetString(GL_VENDOR));
    printf("  GL_RENDERER : %s\n", glGetString(GL_RENDERER));
    printf("  GL_VERSION  : %s\n", glGetString(GL_VERSION));
    printf("  GLSL        : %s\n", glGetString(GL_SHADING_LANGUAGE_VERSION));
    fflush(stdout);

    /* Create offscreen FBO (color + depth) rendered on VideoCore IV */
    GLuint fbo, tex, rbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rbo);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "FBO incomplete: 0x%x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
        return 1;
    }

    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glUseProgram(prog);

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

    glViewport(0, 0, W, H);
    glEnable(GL_DEPTH_TEST);

    float proj[16];
    mat_persp(proj, 1.0f, 1.0f, 0.1f, 50.0f);

    if (headless) {
        double t0 = now_sec();
        int frames = 120;
        for (int i = 0; i < frames; i++) {
            float mv[16], mvp[16];
            mat_rot_xy(mv, i * 0.05f, i * 0.07f, -4.0f);
            mat_mul(mvp, proj, mv);
            glClearColor(0.05f, 0.05f, 0.12f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glUniformMatrix4fv(uMVP, 1, GL_FALSE, mvp);
            glDrawArrays(GL_TRIANGLES, 0, 36);
            glFinish();
        }
        double dt = now_sec() - t0;
        uint8_t px[4] = {0};
        glReadPixels(W/2, H/2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        printf("Rendered %d hardware 3D frames (400x400) in %.2fs -> %.1f FPS!\n", frames, dt, frames / dt);
        printf("Center pixel RGBA = (%u, %u, %u, %u)\n", px[0], px[1], px[2], px[3]);
        return 0;
    }

    /* Live X11 window presentation (auto-supports 16-bit RGB565 and 24/32-bit BGRX) */
    Display *xdpy = XOpenDisplay(NULL);
    if (!xdpy) { fprintf(stderr, "XOpenDisplay failed (set DISPLAY)\n"); return 1; }
    int scr = DefaultScreen(xdpy);
    int depth = DefaultDepth(xdpy, scr);
    Visual *vis = DefaultVisual(xdpy, scr);
    Window win = XCreateSimpleWindow(xdpy, RootWindow(xdpy, scr), 50, 50, W, H, 1, 0, 0);
    XStoreName(xdpy, win, "SML-482 VideoCore IV Hardware 3D (VC4)");
    XSelectInput(xdpy, win, ExposureMask | KeyPressMask);
    XMapWindow(xdpy, win);
    GC gc = XCreateGC(xdpy, win, 0, NULL);

    uint8_t *rgba = malloc(W * H * 4);
    int bpp = (depth <= 16) ? 2 : 4;
    uint8_t *xbuf = malloc(W * H * bpp);
    XImage *img = XCreateImage(xdpy, vis, depth, ZPixmap, 0,
                               (char*)xbuf, W, H, bpp * 8, W * bpp);

    double t0 = now_sec();
    int fcnt = 0;
    float a = 0.0f;
    while (1) {
        while (XPending(xdpy)) {
            XEvent ev;
            XNextEvent(xdpy, &ev);
            if (ev.type == KeyPress) goto done;
        }
        float mv[16], mvp[16];
        mat_rot_xy(mv, a * 0.7f, a, -3.8f);
        mat_mul(mvp, proj, mv);

        glClearColor(0.06f, 0.07f, 0.14f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glUniformMatrix4fv(uMVP, 1, GL_FALSE, mvp);
        glDrawArrays(GL_TRIANGLES, 0, 36);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba);

        if (bpp == 2) {
            uint16_t *dst16 = (uint16_t *)xbuf;
            for (int y = 0; y < H; y++) {
                const uint8_t *src = rgba + (H - 1 - y) * W * 4;
                uint16_t *dst = dst16 + y * W;
                for (int x = 0; x < W; x++) {
                    dst[x] = ((src[0] & 0xF8) << 8) | ((src[1] & 0xFC) << 3) | (src[2] >> 3);
                    src += 4;
                }
            }
        } else {
            uint32_t *dst32 = (uint32_t *)xbuf;
            for (int y = 0; y < H; y++) {
                const uint8_t *src = rgba + (H - 1 - y) * W * 4;
                uint32_t *dst = dst32 + y * W;
                for (int x = 0; x < W; x++) {
                    dst[x] = ((uint32_t)src[0] << 16) | ((uint32_t)src[1] << 8) | src[2];
                    src += 4;
                }
            }
        }
        XPutImage(xdpy, win, gc, img, 0, 0, 0, 0, W, H);
        XFlush(xdpy);
        a += 0.04f;
        fcnt++;
        double now = now_sec();
        if (now - t0 >= 1.0) {
            char title[128];
            snprintf(title, sizeof(title), "SML-482 VideoCore IV 3D (VC4) - %.1f FPS", fcnt / (now - t0));
            XStoreName(xdpy, win, title);
            fcnt = 0;
            t0 = now;
        }
    }
done:
    XCloseDisplay(xdpy);
    return 0;
}
