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
static int W, H, layers, loop, zbits;
static const char *scene, *target;
static Display *d;
static Window w;
static GLuint program;
static int color_loc, alpha_blend, ztest, rejected, costly, rgb, stripe, textured, graded;
static GLfloat v[8];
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

/* Fixed clear, framebuffer and viewport; only the quad width changes.
 * 'layers' is the number of sixteenths of the framebuffer width. */
static void texel(int x, int y, unsigned char *p)
{
    p[0] = (x + 3 * y) & 255;
    p[1] = (y + 2 * x) & 255;
    p[2] = (x ^ y) & 127;
    p[3] = 255;
}
static void setup_draw(void)
{
    program = glCreateProgram();
    const char *vs =
        "#version 120\nvarying vec2 tc; void main(){tc=gl_Vertex.xy*0.5+0.5;gl_Position=gl_Vertex;}";
    char fs[1024] = "#version 120\nvarying vec2 tc; ";
    if (textured)
        strcat(fs, "uniform sampler2D tex;void main(){gl_FragColor=texture2D(tex,tc);}");
    else if (rgb)
        strcat(fs, "uniform vec3 col;void main(){gl_FragColor=vec4(col,1.0);}");
    else if (costly || graded) {
        strcat(fs, "uniform vec4 col;void main(){vec2 p=tc;");
        if (costly)
            for (int j = 0; j < 8; j++)
                strcat(fs, "p=p*col.x+col.y;");
        strcat(fs, "gl_FragColor=vec4(p,col.z,1.0);}");
    } else
        strcat(fs, "uniform vec4 col;void main(){gl_FragColor=col;}");
    glAttachShader(program, shader(GL_VERTEX_SHADER, vs));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(program);
    int ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    assert(ok);
    glUseProgram(program);
    color_loc = glGetUniformLocation(program, "col");
    assert(textured || color_loc >= 0);
    if (textured) {
        GLubyte *data = malloc(W * H * 4);
        assert(data);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                texel(x, y, data + 4 * (x + W * y));
        GLuint tex;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
        free(data);
        int u = glGetUniformLocation(program, "tex");
        assert(u >= 0);
        glUniform1i(u, 0);
    }
    float right = 2.f * stripe / W - 1.f;
    float points[] = {-1, -1, right, -1, -1, 1, right, 1};
    memcpy(v, points, sizeof(v));
    glVertexPointer(2, GL_FLOAT, 0, v);
    glEnableClientState(GL_VERTEX_ARRAY);
    glViewport(0, 0, W, H);
    glDisable(GL_DITHER);
    if (ztest) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glClearDepth(rejected ? .125 : 1.0);
    }
    if (alpha_blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
}
static int paint(int i, int check)
{
    float t = (float)(i % 256) / 255.f;
    float col[] = {costly ? .975f : .68f, costly ? .012f : .5f, t, alpha_blend ? .5f : 1.f};
    float bg[] = {t, .12f, .26f, 1.f};
    glClearColor(bg[0], bg[1], bg[2], bg[3]);
    glClear(GL_COLOR_BUFFER_BIT | (ztest ? GL_DEPTH_BUFFER_BIT : 0));
    if (stripe) {
        if (rgb)
            glUniform3fv(color_loc, 1, col);
        else if (!textured)
            glUniform4fv(color_loc, 1, col);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    if (!check)
        return 0;
    int worst = 0;
    GLubyte *pixels = malloc(W * H * 4);
    assert(pixels);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    assert(glGetError() == GL_NO_ERROR);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float p[] = {col[0], col[1], col[2]};
            if (costly || graded) {
                p[0] = (x + .5f) / W;
                p[1] = (y + .5f) / H;
                if (costly)
                    for (int j = 0; j < 8; j++) {
                        p[0] = p[0] * col[0] + col[1];
                        p[1] = p[1] * col[0] + col[1];
                    }
            }
            GLubyte tex[4];
            if (textured)
                texel(x, y, tex);
            for (int k = 0; k < 3; k++) {
                float f =
                    x >= stripe || rejected
                        ? bg[k]
                        : (alpha_blend ? (p[k] + bg[k]) * .5f : (textured ? tex[k] / 255.f : p[k]));
                int error = abs((int)pixels[4 * (y * W + x) + k] - (int)lroundf(f * 255.f));
                if (error > worst)
                    worst = error;
                if (error > 2) {
                    fprintf(stderr, "invalid %s x=%d y=%d c=%d got %u wanted %.2f\n", scene, x, y,
                            k, pixels[4 * (y * W + x) + k], f * 255.f);
                    exit(3);
                }
            }
        }
    free(pixels);
    return worst;
}
static void pass(int i)
{
    paint(i, 0);
    glXSwapBuffers(d, w);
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
        fprintf(stderr, "area window width height scene sixteenths duration_ms finish_every\n");
        return 2;
    }
    target = argv[1];
    W = atoi(argv[2]);
    H = atoi(argv[3]);
    scene = argv[4];
    layers = atoi(argv[5]);
    int length = atoi(argv[6]);
    loop = atoi(argv[7]);
    assert(rt("window") && layers >= 0 && layers <= 16 && length >= 100 && length <= 30000 &&
           W >= 256 && W <= 1600 && H >= 256 && H <= 768 && W % 16 == 0);
    assert(loop >= 0 && loop <= 32);
    stripe = W * layers / 16;
    alpha_blend = is("alpha");
    rejected = is("zreject");
    ztest = rejected || is("zpass");
    costly = ztest || is("mad");
    rgb = is("old");
    textured = is("raw");
    graded = is("grade");
    assert(alpha_blend || rgb || costly || textured || graded || is("flat"));
    d = XOpenDisplay(NULL);
    assert(d);
    int s = DefaultScreen(d);
    assert((DisplayWidth(d, s) == W && DisplayHeight(d, s) == H));
    int need_z = ztest;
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
    assert(bits[0] == 8 && bits[1] == 8 && bits[2] == 8);
    int error0 = paint(123, 1);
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
        if (loop && n % loop == 0)
            glFinish();
    } while (ns() - start < length * 1000000LL);
    glFinish();
    long long end = ns();
    double cpu = cpu_ms() - cpu_start;
    assert(!glGetError());
    int error1 = paint(582, 1);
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
