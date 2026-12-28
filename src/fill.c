/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 */
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xlib.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <unistd.h>
#include <sys/resource.h>
#include <stdint.h>
static int W, H, layers, loop, ring, zbits;
static const char *scene, *target;
static Display *d;
static Window w;
static GLuint fb[4], rb[4], depth[4], program;
static int color_loc, alpha_blend, ztest, zreverse, add, clear, only, fixed, quad;
static GLfloat v[18];
static int is(const char *id)
{
    return !strcmp(scene, id);
}
static int rt(const char *id)
{
    return !strcmp(target, id);
}
static long long ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
}
static GLuint shader(GLenum type, const char *s)
{
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &s, NULL);
    glCompileShader(sh);
    GLint ok;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char msg[512];
        glGetShaderInfoLog(sh, 512, NULL, msg);
        fprintf(stderr, "%s\n", msg);
        exit(2);
    }
    return sh;
}

static void vertices(float z)
{
    const GLfloat tri[] = {-1, -1, z, 3, -1, z, -1, 3, z};
    const GLfloat rect[] = {-1, -1, z, 1, -1, z, 1, 1, z, -1, -1, z, 1, 1, z, -1, 1, z};
    memcpy(v, quad ? rect : tri, quad ? sizeof(rect) : sizeof(tri));
}
static void setup_draw(void)
{
    program = glCreateProgram();
    glAttachShader(program,
                   shader(GL_VERTEX_SHADER, "#version 120\nvoid main(){gl_Position=gl_Vertex;}"));
    glAttachShader(
        program, shader(GL_FRAGMENT_SHADER,
                        fixed ? "#version 120\nvoid main(){gl_FragColor=vec4(0.25,0.50,0.75,1.0);}"
                              : "#version 120\nuniform vec4 col;void main(){gl_FragColor=col;}"));
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    assert(ok);
    glUseProgram(program);
    color_loc = glGetUniformLocation(program, "col");
    assert(fixed || color_loc >= 0);
    glVertexPointer(3, GL_FLOAT, 0, v);
    glEnableClientState(GL_VERTEX_ARRAY);
    glViewport(0, 0, W, H);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DITHER);
    if (alpha_blend || add) {
        glEnable(GL_BLEND);
        glBlendFunc(add ? GL_ONE : GL_SRC_ALPHA, add ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
    }
    if (ztest) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
    }
}
static void paint(int frame, float *ref)
{
    if (ring)
        glBindFramebuffer(GL_FRAMEBUFFER, fb[frame % ring]);
    float base = 0.48f + 0.24f * sinf(frame * 0.007f);
    float bg[3] = {only ? base : 0.0f, only ? 0.36f : 0.0f, only ? 0.55f : 0.0f};
    if (ref)
        memcpy(ref, bg, sizeof(bg));
    if (clear) {
        glClearColor(bg[0], bg[1], bg[2], 1.f);
        glClear(GL_COLOR_BUFFER_BIT | (ztest ? GL_DEPTH_BUFFER_BIT : 0));
    }
    if (only)
        return;
    for (int i = 0; i < layers; i++) {
        float a = (i + 1.f) / (layers + 1.f);
        float col[] = {base * 0.78f + 0.2f * a, 0.14f + 0.68f * a, 0.85f - 0.62f * a};
        if (fixed) {
            col[0] = .25f;
            col[1] = .5f;
            col[2] = .75f;
        }
        if (add)
            for (int k = 0; k < 3; k++)
                col[k] /= layers;
        glUniform4f(color_loc, col[0], col[1], col[2], alpha_blend ? .5f : 1.f);
        vertices(ztest ? (zreverse ? 1.f - 2 * a : 2 * a - 1.f) : 0.f);
        glDrawArrays(GL_TRIANGLES, 0, quad ? 6 : 3);
        if (ref && (!ztest || zreverse || i == 0)) {
            for (int k = 0; k < 3; k++)
                ref[k] = add ? ref[k] + col[k] : (alpha_blend ? (ref[k] + col[k]) * .5f : col[k]);
        }
    }
}
static int verify(int frame, int tol)
{
    const int points[][2] = {{0, 0},         {W - 1, 0},     {W / 2, H / 2},  {0, H - 1},
                             {W - 1, H - 1}, {W / 3, H / 5}, {W - 17, H - 23}};
    float ref[3];
    paint(frame, ref);
    int maxerr = 0;
    for (unsigned j = 0; j < sizeof(points) / sizeof(points[0]); j++) {
        GLubyte pixel[4] = {0};
        glReadPixels(points[j][0], points[j][1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        for (int k = 0; k < 3; k++) {
            int diff = abs((int)pixel[k] - (int)lroundf(ref[k] * 255.f));
            if (diff > maxerr)
                maxerr = diff;
            if (diff > tol) {
                fprintf(stderr, "invalid %s %d,%d channel %d got %d expected %.1f max %d\n", scene,
                        points[j][0], points[j][1], k, pixel[k], ref[k] * 255, tol);
                exit(3);
            }
        }
    }
    assert(glGetError() == GL_NO_ERROR);
    return maxerr;
}
static void pass(int i)
{
    paint(i, NULL);
    if (ring)
        glFlush();
    else
        glXSwapBuffers(d, w);
    if (loop)
        glFinish();
}
static double cpu_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
int main(int argc, char **argv)
{
    if (argc != 8) {
        fprintf(stderr, "fill target width height scene layers duration_ms serialized\n");
        return 2;
    }
    target = argv[1];
    W = atoi(argv[2]);
    H = atoi(argv[3]);
    scene = argv[4];
    layers = atoi(argv[5]);
    int length = atoi(argv[6]);
    loop = atoi(argv[7]);
    ring = rt("window") ? 0 : rt("single") ? 1 : 3;
    assert(rt("window") || rt("single") || rt("rgba8") || rt("rgb565") || rt("rgba4") ||
           rt("rgb5a1"));
    assert(layers >= 1 && layers <= 64 && length >= 100 && length <= 30000 && W >= 64 &&
           W <= 1600 && H >= 64 && H <= 768);
    alpha_blend = is("alpha");
    add = is("add");
    zreverse = is("back");
    ztest = zreverse || is("front");
    only = is("only");
    fixed = is("fixed");
    quad = is("quad");
    clear = ztest || only || add || alpha_blend || is("clear") || is("zalloc");
    assert(clear || quad || fixed || is("flat"));
    d = XOpenDisplay(NULL);
    assert(d);
    int s = DefaultScreen(d);
    assert(ring || (DisplayWidth(d, s) == W && DisplayHeight(d, s) == H));
    int need_z = ztest || is("zalloc");
    int opts[] = {GLX_RGBA,
                  GLX_DOUBLEBUFFER,
                  GLX_RED_SIZE,
                  8,
                  GLX_GREEN_SIZE,
                  8,
                  GLX_BLUE_SIZE,
                  8,
                  GLX_DEPTH_SIZE,
                  need_z && !ring ? 24 : 0,
                  None};
    XVisualInfo *vi = glXChooseVisual(d, s, opts);
    assert(vi && vi->depth == 24);
    Window root = RootWindow(d, s);
    XSetWindowAttributes attr = {.colormap = XCreateColormap(d, root, vi->visual, AllocNone),
                                 .override_redirect = True,
                                 .border_pixel = 0};
    w = XCreateWindow(d, root, 0, 0, W, H, 0, vi->depth, InputOutput, vi->visual,
                      CWColormap | CWBorderPixel | CWOverrideRedirect, &attr);
    if (!ring)
        XMapRaised(d, w);
    XSync(d, False);
    GLXContext ctx = glXCreateContext(d, vi, NULL, True);
    assert(ctx && glXIsDirect(d, ctx));
    assert(glXMakeCurrent(d, w, ctx));
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    assert(gpu && strstr(gpu, "SGX535"));
    if (ring) {
        GLuint format = rt("rgb565")   ? GL_RGB565
                        : rt("rgba4")  ? GL_RGBA4
                        : rt("rgb5a1") ? GL_RGB5_A1
                                       : GL_RGBA8;
        glGenFramebuffers(ring, fb);
        glGenRenderbuffers(ring, rb);
        if (need_z)
            glGenRenderbuffers(ring, depth);
        for (int i = 0; i < ring; i++) {
            glBindFramebuffer(GL_FRAMEBUFFER, fb[i]);
            glBindRenderbuffer(GL_RENDERBUFFER, rb[i]);
            glRenderbufferStorage(GL_RENDERBUFFER, format, W, H);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[i]);
            if (need_z) {
                glBindRenderbuffer(GL_RENDERBUFFER, depth[i]);
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                          depth[i]);
            }
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
                glGetError() != GL_NO_ERROR) {
                fprintf(stderr, "unsupported target %s\n", target);
                return 4;
            }
        }
    } else {
        PFNGLXSWAPINTERVALEXTPROC interval =
            (PFNGLXSWAPINTERVALEXTPROC)glXGetProcAddress((const GLubyte *)"glXSwapIntervalEXT");
        assert(interval);
        interval(d, w, 0);
    }
    setup_draw();
    int samples, bits[4];
    glGetIntegerv(GL_SAMPLES, &samples);
    assert(!samples);
    glGetIntegerv(GL_RED_BITS, &bits[0]);
    glGetIntegerv(GL_GREEN_BITS, &bits[1]);
    glGetIntegerv(GL_BLUE_BITS, &bits[2]);
    glGetIntegerv(GL_ALPHA_BITS, &bits[3]);
    glGetIntegerv(GL_DEPTH_BITS, &zbits);
    assert(!need_z || zbits >= 16);
    int tol = (bits[0] == 4 ? 17 : bits[0] == 5 ? 8 : 2) + (add ? layers / 2 : alpha_blend ? 2 : 0);
    int error0 = verify(123, tol);
    int i = 0;
    long long warm = ns();
    do {
        pass(i++);
    } while (i < 4 || ns() - warm < 220000000LL);
    glFinish();
    assert(!glGetError());
    int n = 0;
    double cpu_start = cpu_ms();
    long long start = ns();
    do {
        pass(i + n++);
    } while (ns() - start < length * 1000000LL);
    glFinish();
    long long end = ns();
    double cpu = cpu_ms() - cpu_start;
    assert(!glGetError());
    int error1 = verify(582, tol);
    struct rusage usage;
    getrusage(RUSAGE_SELF, &usage);
    printf(
        "{\"t0\":%lld,\"t1\":%lld,\"warm\":%d,\"frames\":%d,\"ms\":%.6f,\"cpu_ms\":%.5f,\"rss_kb\":%ld,\"err\":[%d,%d],\"bits\":[%d,%d,%d,%d],\"z\":%d,\"renderer\":\"%s\"}\n",
        start, end, i, n, (end - start) / 1e6 / n, cpu / n, usage.ru_maxrss, error0, error1,
        bits[0], bits[1], bits[2], bits[3], zbits, gpu);
    fflush(stdout);
    glXMakeCurrent(d, None, NULL);
    glXDestroyContext(d, ctx);
    XDestroyWindow(d, w);
    XCloseDisplay(d);
    return 0;
}
