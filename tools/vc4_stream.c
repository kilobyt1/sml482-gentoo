#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define W 400
#define H 400
#define PORT 5950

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

/* Ultra-fast RLE16 encoder:
 *   header u16:
 *     bit 15 == 1 -> repeat next u16 (header & 0x7fff) times
 *     bit 15 == 0 -> literal run of (header) u16 pixels
 */
static size_t rle16_encode(const uint16_t *in, size_t n, uint16_t *out) {
    size_t i = 0, o = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 32767 && in[i + run] == in[i]) run++;
        if (run >= 3) {
            out[o++] = (uint16_t)(0x8000 | run);
            out[o++] = in[i];
            i += run;
        } else {
            size_t lit_start = i;
            size_t lit = 0;
            while (i < n && lit < 32767) {
                if (i + 2 < n && in[i] == in[i+1] && in[i] == in[i+2]) break;
                i++; lit++;
            }
            out[o++] = (uint16_t)lit;
            memcpy(out + o, in + lit_start, lit * 2);
            o += lit;
        }
    }
    return o * 2;
}

static int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) return -1;
        p += n; len -= n;
    }
    return 0;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);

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

    printf("VC4 Streamer ready: %s / %s on TCP :%d\n",
           glGetString(GL_RENDERER), glGetString(GL_VERSION), PORT);
    fflush(stdout);

    GLuint fbo, tex, rbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, W, H, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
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
    glViewport(0, 0, W, H);
    glEnable(GL_DEPTH_TEST);

    float proj[16];
    mat_persp(proj, 1.0f, 1.0f, 0.1f, 50.0f);

    uint8_t *rgba = malloc(W * H * 4);
    uint16_t *rgb565 = malloc(W * H * 2);
    uint16_t *comp = malloc(W * H * 4 + 4096);

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = INADDR_ANY };
    if (bind(srv, (struct sockaddr*)&addr, sizeof(addr)) < 0) { perror("bind"); return 1; }
    listen(srv, 2);

    float a = 0.0f;
    while (1) {
        int cli = accept(srv, NULL, NULL);
        if (cli < 0) continue;
        setsockopt(cli, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int sndbuf = 256 * 1024;
        setsockopt(cli, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
        printf("Client connected!\n"); fflush(stdout);

        while (1) {
            float mv[16], mvp[16];
            mat_rot_xy(mv, a * 0.7f, a, -3.8f);
            mat_mul(mvp, proj, mv);

            glClearColor(0.06f, 0.07f, 0.14f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glUniformMatrix4fv(uMVP, 1, GL_FALSE, mvp);
            glDrawArrays(GL_TRIANGLES, 0, 36);
            glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, rgb565);

            uint32_t clen = (uint32_t)rle16_encode(rgb565, W * H, comp);
            uint32_t hdr[3] = { 0x34435653 /* 'SVC4' */, ((uint32_t)W << 16) | H, clen };
            if (send_all(cli, hdr, sizeof(hdr)) < 0 || send_all(cli, comp, clen) < 0)
                break;
            a += 0.03f;
        }
        printf("Client disconnected.\n"); fflush(stdout);
        close(cli);
    }
    return 0;
}
