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
static int color_loc, add;
static GLfloat v[8];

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

/* Compare three ways to cover the same solid boxes. Do not use the
 * geometry version for textured or perspectively projected content. */
enum { VIEW, SCISSOR, GEOMETRY };
static int kind, over;
static unsigned char *ref, *result;
static void setup_draw(void)
{
    const char *vs = "#version 120\nattribute vec2 pos;void main(){gl_Position=vec4(pos,0,1);}";
    const char *fs = "#version 120\nuniform vec4 col;void main(){gl_FragColor=col;}";
    program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, vs));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(program, 0, "pos");
    glLinkProgram(program);
    int ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    assert(ok);
    glUseProgram(program);
    color_loc = glGetUniformLocation(program, "col");
    assert(color_loc >= 0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, v);
    glEnableVertexAttribArray(0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_DITHER);
    if (add) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
    }
    ref = calloc(4, W * H);
    result = calloc(4, W * H);
    assert(ref && result);
}
static void box(int x, int y, int width, int height, int id, int check)
{
    assert(x >= 0 && y >= 0 && x + width <= W && y + height <= H && width > 0 && height > 0);
    int full = (width == W && height == H);
    if (kind == VIEW)
        glViewport(x, y, width, height);
    else
        glViewport(0, 0, W, H);
    if (kind == SCISSOR && !full) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(x, y, width, height);
    } else
        glDisable(GL_SCISSOR_TEST);
    float l = -1, b = -1, r = 1, t = 1;
    if (kind != VIEW) {
        l = x * (2.f / W) - 1.f;
        b = y * (2.f / H) - 1.f;
        r = (x + width) * (2.f / W) - 1.f;
        t = (y + height) * (2.f / H) - 1.f;
        if (kind == SCISSOR && !full && add) {
            l = -1;
            r = 1;
            b = -1;
            t = 1;
        }
    }
    if (over && !full) {
        l = b = -16.f;
        r = t = 16.f;
    }
    float p[8] = {l, b, r, b, l, t, r, t};
    memcpy(v, p, sizeof(v));
    unsigned char rgba[] = {11 + id * 57 % 221, 5 + id * 31 % 235, 1 + id * 79 % 215, 255};
    if (add)
        for (int k = 0; k < 4; k++)
            rgba[k] = (id + 2 * k) % 6 + 1;
    glUniform4f(color_loc, rgba[0] / 255.f, rgba[1] / 255.f, rgba[2] / 255.f, rgba[3] / 255.f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (check)
        for (int row = y; row < y + height; row++) {
            unsigned char *dest = ref + 4 * (row * W + x);
            for (int i = 0; i < width; i++, dest += 4) {
                if (!add)
                    memcpy(dest, rgba, 4);
                else
                    for (int k = 0; k < 4; k++)
                        dest[k] += rgba[k];
            }
        }
}
static void paint(int frame, int check)
{
    if (ring)
        glBindFramebuffer(GL_FRAMEBUFFER, fb[frame % ring]);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, W, H);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    if (check)
        memset(ref, 0, 4 * W * H);
    int id = frame % 41;
    box(0, 0, W, H, id++, check);
    const char *s = scene + 1;
    for (int i = 0; i < layers; i++) {
        int edge = 1 + (i * 13 + 47) % (H / 3);
        if (!strcmp(s, "reach") || !strcmp(s, "rebind") || !strcmp(s, "cornercut")) {
            int x = (i * 37 + frame * 3) % (W - 71), y = (i * 13 + frame * 7) % (H - 69);
            if (!strcmp(s, "cornercut")) {
                x = (i & 1) ? W - 71 : 0;
                y = (i & 2) ? H - 69 : 0;
            }
            over = 1;
            box(x, y, 71, 69, id++, check);
            if (!strcmp(s, "rebind")) {
                /* Same cut, now reachable from the whole framebuffer. */
                kind = SCISSOR;
                box(x, y, 71, 69, id++, check);
                kind = VIEW;
            }
            over = 0;
        } else if (!strcmp(s, "bar"))
            box(0, 48, W, H - 48, id++, check);
        else if (!strcmp(s, "icon"))
            box(W - 97 - 11 * (i % 4), 17, 79, 73, id++, check);
        else if (!strcmp(s, "inset"))
            box(3, 11, W - 8, H - 17, id++, check);
        else if (!strcmp(s, "row"))
            box(0, H - 64, W, 64, id++, check);
        else if (!strcmp(s, "corner"))
            box(0, 0, W / 2 + 7, H / 2 + 3, id++, check);
        else if (!strcmp(s, "axis")) {
            switch (i % 4) {
            case 0:
                box(0, 0, W, H - edge, id++, check);
                break;
            case 1:
                box(edge, 0, W - edge, H, id++, check);
                break;
            case 2:
                box(0, edge, W, H - edge, id++, check);
                break;
            default:
                box(0, 0, W - edge, H, id++, check);
                break;
            }
        } else if (!strcmp(s, "move")) {
            box(0, edge, W, H - edge, id++, check);
            continue;
        } else if (!strcmp(s, "slides")) {
            box(17 + edge, 11, W / 2, H - 23, id++, check);
            continue;
        } else if (!strcmp(s, "random")) {
            int x = (id * 31) % (W / 3), y = (id * 53) % (H / 3);
            box(x, y, W - x - id % (W / 4), H - y - id % (H / 4), id, check);
            id++;
            continue;
        } else
            abort();
        /* Restore the full mask for a tiny draw. */
        int save = kind;
        kind = GEOMETRY;
        box(0, 0, 7, 9, id++, check);
        kind = save;
    }
}
static int verify(int frame, int channels)
{
    paint(frame, 1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, result);
    assert(!glGetError());
    unsigned errors = 0;
    for (int i = 0; i < W * H; i++)
        if (memcmp(ref + i * 4, result + i * 4, channels)) {
            if (!errors)
                fprintf(stderr, "invalid %s %d,%d wanted %u/%u/%u/%u got %u/%u/%u/%u\n", scene,
                        i % W, i / W, ref[i * 4], ref[i * 4 + 1], ref[i * 4 + 2], ref[i * 4 + 3],
                        result[i * 4], result[i * 4 + 1], result[i * 4 + 2], result[i * 4 + 3]);
            errors++;
        }
    if (errors) {
        fprintf(stderr, "%u differing pixels\n", errors);
        exit(3);
    }
    return 0;
}
static void pass(int i)
{
    paint(i, 0);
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
        fprintf(stderr, "cut target width height scene layers duration_ms serialized\n");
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
    assert(rt("window") || rt("rgba8"));
    assert(layers >= 1 && layers <= 16 && length >= 100 && length <= 30000 && W >= 256 &&
           W <= 1600 && H >= 256 && H <= 768);
    kind = scene[0] == 'v' ? VIEW : scene[0] == 's' ? SCISSOR : GEOMETRY;
    assert(scene[0] == 'v' || scene[0] == 's' || scene[0] == 'g');
    add = ring != 0;
    d = XOpenDisplay(NULL);
    assert(d);
    int s = DefaultScreen(d);
    assert(ring || (DisplayWidth(d, s) == W && DisplayHeight(d, s) == H));
    int need_z = 0;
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
    assert(bits[0] == 8 && bits[1] == 8 && bits[2] == 8 && (!ring || bits[3] == 8));
    int error0 = verify(123, ring ? 4 : 3);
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
    int error1 = verify(582, ring ? 4 : 3);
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
    free(result);
    free(ref);
    return 0;
}
