/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 */
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xlib.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
static int W, H, loop, zbits;
static const char *scene, *target;
static Display *d;
static Window w;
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

struct vertex {
    GLfloat x, y, z, u, v;
};
static struct vertex vertices[4 * 400];
static GLuint indices[6 * 400];
static int cell;
static void setup_draw(void)
{
    glDisable(GL_DITHER);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    GLuint program = glCreateProgram();
    const char *vs =
        "#version 120\nattribute vec2 uv; varying vec2 tc; void main(){tc=uv; gl_Position=gl_Vertex;}";
    const char *fs =
        "#version 120\nuniform sampler2D tex;varying vec2 tc;void main(){gl_FragColor=texture2D(tex,tc);}";
    glAttachShader(program, shader(GL_VERTEX_SHADER, vs));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(program, 1, "uv");
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    assert(ok);
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "tex"), 0);
    GLubyte palette[8 * 4];
    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < 3; k++)
            palette[i * 4 + k] = 255 * ((i >> k) & 1);
        palette[i * 4 + 3] = 255;
    }
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, palette);
    for (unsigned i = 0; i < 400; i++) {
        unsigned base = 4 * i;
        GLuint t[] = {base, base + 1, base + 2, base, base + 2, base + 3};
        memcpy(indices + 6 * i, t, sizeof(t));
    }
    glVertexPointer(3, GL_FLOAT, sizeof(vertices[0]), vertices);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(vertices[0]), &vertices[0].u);
    glEnableVertexAttribArray(1);
    glViewport(0, 0, W, H);
    assert(!glGetError());
}
/* Send the same planar primitives with an identical transform on either
 * side of a batch of fully occluded geometry. Red should become green
 * everywhere under GL_EQUAL. Record a disagreement, never hide it. */
static void draw_grid(int y, int width, int height, unsigned texel)
{
    for (int col = 0; col < W / width; ++col) {
        float z = texel == 4 ? .75f : -.75f + (col + 1) * 0x1p-24f;
        for (int n = 0; n < 4; ++n) {
            int x = (col + (n == 1 || n == 2)) * width;
            int yy = y + (n >= 2) * height;
            vertices[4 * col + n] =
                (struct vertex){2.f * x / W - 1, 2.f * yy / H - 1, z, (texel + .5f) / 8, .5f};
        }
    }
    glDrawElements(GL_TRIANGLES, 6 * (W / width), GL_UNSIGNED_INT, indices);
}
/* Alternate the final colour on every swap. Only read the front buffer after
 * presenting: reading the back buffer here would itself end the job we test. */
static int pass(int seed, int check)
{
    const int blue = (seed & 1) ? 255 : 0;
    if (check)
        fprintf(stderr, "ZBEGIN %d\n", seed);
    glDepthFunc(GL_LESS);
    glClearColor(.1f, .3f, .5f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    draw_grid(0, 50, H, 1);
    for (int i = 0; i < cell; i++)
        draw_grid(i * 8, 8, 8, 4);
    glDepthFunc(GL_EQUAL);
    draw_grid(0, 50, H, blue ? 6 : 2);
    glXSwapBuffers(d, w);
    if (!check)
        return 0;
    glFinish();
    GLubyte *pixels = malloc(4 * W * H);
    assert(pixels);
    glReadBuffer(GL_FRONT);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glReadBuffer(GL_BACK);
    assert(!glGetError());
    int errors = 0, red = 0, previous = 0;
    for (int i = 0; i < W * H; i++) {
        const GLubyte *p = pixels + 4 * i;
        if (p[0] || p[1] != 255 || p[2] != blue) {
            errors++;
            red += p[0] == 255 && !p[1] && !p[2];
            previous += !p[0] && p[1] == 255 && p[2] == 255 - blue;
        }
    }
    free(pixels);
    fprintf(stderr, "ZEND %d %d %d %d\n", seed, errors, red, previous);
    return errors;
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
        fprintf(stderr, "zswap window width height scene factor duration_ms zero\n");
        return 2;
    }
    target = argv[1];
    W = atoi(argv[2]);
    H = atoi(argv[3]);
    scene = argv[4];

    int factor = atoi(argv[5]);
    int length = atoi(argv[6]);
    loop = atoi(argv[7]);
    assert(rt("window") && W == 1600 && H == 768 && (!strcmp(scene, "drop") || !strcmp(scene, "keep") || !strcmp(scene, "both") || !strcmp(scene, "normal")) && factor >= 0 &&
           factor <= 96 && length >= 1000 && length <= 30000 && loop == 0);
    cell = factor;
    d = XOpenDisplay(NULL);
    assert(d);
    int s = DefaultScreen(d);
    assert((DisplayWidth(d, s) == W && DisplayHeight(d, s) == H));
    int need_z = 1;
    int opts[] = {
        GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE,    8,   GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE,
        8,        GLX_DEPTH_SIZE,   need_z ? 24 : 0, None};
    XVisualInfo *vi = glXChooseVisual(d, s, opts);
    assert(vi && vi->depth == 24);
    Window root = RootWindow(d, s);
    XSetWindowAttributes attr = {.colormap = XCreateColormap(d, root, vi->visual, AllocNone),
                                 .override_redirect = True,
                                 .border_pixel = 0};
    w = XCreateWindow(d, root, 0, 0, W, H, 0, vi->depth, InputOutput, vi->visual,
                      CWColormap | CWBorderPixel | CWOverrideRedirect, &attr);
    XMapRaised(d, w);
    XSync(d, False);
    GLXContext ctx = glXCreateContext(d, vi, NULL, True);
    assert(ctx && glXIsDirect(d, ctx));
    assert(glXMakeCurrent(d, w, ctx));
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    assert(gpu && strstr(gpu, "SGX535"));
    {
        PFNGLXSWAPINTERVALEXTPROC interval =
            (PFNGLXSWAPINTERVALEXTPROC)glXGetProcAddress((const GLubyte *)"glXSwapIntervalEXT");
        assert(interval);
        interval(d, w, 1);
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
    assert(bits[0] == 8 && bits[1] == 8 && bits[2] == 8);
    int error0 = 0;
    int i = 0;
    long long warm = ns();
    do {
        pass(i++, 0);
    } while (i < 8 || ns() - warm < 220000000LL);
    glFinish();
    assert(!glGetError());
    for (int k = 0; k < 4; ++k)
        error0 += pass(i++, 1);
    int n = 0;
    double cpu_start = cpu_ms();
    long long start = ns();
    do {
        pass(i + n++, 0);
        if (loop && n % loop == 0)
            glFinish();
    } while (ns() - start < length * 1000000LL);
    glFinish();
    long long end = ns();
    double cpu = cpu_ms() - cpu_start;
    assert(!glGetError());
    int error1 = 0;
    for (int k = 0; k < 4; ++k)
        error1 += pass(i + n + k, 1);
    struct rusage usage;
    getrusage(RUSAGE_SELF, &usage);
    printf("{\"t0\":%lld,\"t1\":%lld,\"warm\":%d,\"frames\":%d,\"ms\":%.6f,\"cpu_"
           "ms\":%.5f,\"rss_kb\":%ld,\"err\":[%d,%d],\"bits\":[%d,%d,%d,%d],"
           "\"z\":%d,\"renderer\":\"%s\"}\n",
           start, end, i, n, (end - start) / 1e6 / n, cpu / n, usage.ru_maxrss, error0, error1,
           bits[0], bits[1], bits[2], bits[3], zbits, gpu);
    fflush(stdout);
    glXMakeCurrent(d, None, NULL);
    glXDestroyContext(d, ctx);
    XDestroyWindow(d, w);
    XCloseDisplay(d);
    return 0;
}
