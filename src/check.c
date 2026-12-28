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

/* Compare all pixels of a 32x32 grid, including alpha. Each tile has a distinct
 * uniform. The serialized result stores one sample per tile after verifying all
 * pixels within that tile are identical. This is a correctness test only. */
enum { T = 8, N = 32, W = N * T };
static const GLubyte background[4] = {19, 47, 213, 85};
static GLubyte pixels[W][W][4], refs[N * N][4];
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

static uint32_t seed = 11930839;
static float val(unsigned i, unsigned c)
{
    unsigned x = (i + 79u * c) & 255u;
    seed = seed * 1664525u + 1013904223u;
    switch (i >> 8) {
    case 0:
        return x / 255.f;
    case 1:
        return (float)(seed >> 8) / 16777215.f;
    case 2:
        return (x + 0.5f) / 255.f; /* exact half steps before F32 rounding */
    default:
        return (i & 1u) ? ((c == 1u) ? 1.25f : -.25f) : (float)(seed >> 8) / 16777215.f;
    }
}
static float clamp(float a)
{
    return fmaxf(0, fminf(a, 1));
}
int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const char *s = argv[1];
    int rgb = !strcmp(s, "rgb") || !strcmp(s, "half") || !strcmp(s, "rgb_blend");
    int half = !strcmp(s, "half"), add = !strcmp(s, "add"),
        mix = !strcmp(s, "blend") || !strcmp(s, "rgb_blend");
    int rev = !strcmp(s, "rev"), mask = !strcmp(s, "mask"), partial = !strcmp(s, "partial");
    assert(rgb || mix || add || rev || mask || partial || !strcmp(s, "rgba"));
    Display *d = XOpenDisplay(NULL);
    assert(d);
    int opts[] = {GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8,
                  None};
    XVisualInfo *vi = glXChooseVisual(d, DefaultScreen(d), opts);
    assert(vi);
    Window root = RootWindow(d, DefaultScreen(d));
    XSetWindowAttributes attr = {.colormap = XCreateColormap(d, root, vi->visual, AllocNone),
                                 .override_redirect = True,
                                 .border_pixel = 0};
    Window w = XCreateWindow(d, root, 0, 0, W, W, 0, vi->depth, InputOutput, vi->visual,
                             CWColormap | CWBorderPixel | CWOverrideRedirect, &attr);
    GLXContext ctx = glXCreateContext(d, vi, NULL, True);
    assert(ctx && glXIsDirect(d, ctx));
    assert(glXMakeCurrent(d, w, ctx));
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    assert(gpu && strstr(gpu, "SGX535"));
    GLuint rb, fb;
    glGenFramebuffers(1, &fb);
    glGenRenderbuffers(1, &rb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, W);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    int alpha;
    glGetIntegerv(GL_ALPHA_BITS, &alpha);
    assert(alpha == 8);
    GLuint p = glCreateProgram();
    glAttachShader(p,
                   shader(GL_VERTEX_SHADER, "#version 120\nvoid main(){gl_Position=gl_Vertex;}"));
    const char *fs =
        half  ? "#version 120\nuniform vec3 col;void main(){gl_FragColor=vec4(col,0.5);}"
        : rgb ? "#version 120\nuniform vec3 col;void main(){gl_FragColor=vec4(col,1.0);}"
              : "#version 120\nuniform vec4 col;void main(){gl_FragColor=col;}";
    glAttachShader(p, shader(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(p);
    int ok;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    assert(ok);
    glUseProgram(p);
    GLint loc = glGetUniformLocation(p, "col");
    assert(loc >= 0);
    /* Two triangles fit inside each small viewport without a scissor or bleed. */
    const GLfloat xy[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glVertexPointer(2, GL_FLOAT, 0, xy);
    glEnableClientState(GL_VERTEX_ARRAY);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_DITHER);
    glDisable(GL_BLEND);
    glClearColor(background[0] / 255.f, background[1] / 255.f, background[2] / 255.f,
                 background[3] / 255.f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (add || mix || rev || partial) {
        glEnable(GL_BLEND);
        if (add || rev)
            glBlendFunc(GL_ONE, GL_ONE);
        else
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        if (rev)
            glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
    }
    if (mask || partial)
        glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
    assert(!glGetError());
    long long start = ns();
    for (unsigned i = 0; i < N * N; i++) {
        glViewport((i % N) * T, (i / N) * T, T, T);
        GLfloat col[4];
        for (unsigned c = 0; c < 4; c++)
            col[c] = val(i, c);
        if (rgb) {
            col[3] = half ? 0.5f : 1.0f;
            glUniform3fv(loc, 1, col);
        } else
            glUniform4fv(loc, 1, col);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        float a = clamp(col[3]);
        for (unsigned c = 0; c < 4; c++) {
            float f = clamp(col[c]), g = background[c] / 255.f;
            float result = add ? f + g : rev ? g - f : mix || partial ? (f * a + g * (1 - a)) : f;
            if ((mask || partial) && (c & 1u))
                result = g;
            refs[i][c] = (GLubyte)lroundf(255.f * clamp(result));
        }
    }
    glReadPixels(0, 0, W, W, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    assert(glGetError() == GL_NO_ERROR);
    long long end = ns();
    int worst[4] = {0}, diffs[4] = {0}, uniformity = 0;
    for (unsigned y = 0; y < W; y++)
        for (unsigned x = 0; x < W; x++) {
            unsigned i = (y / T) * N + x / T;
            if (memcmp(pixels[y][x], pixels[y / T * T][x / T * T], 4))
                uniformity++;
            for (unsigned c = 0; c < 4; c++) {
                int e = abs((int)pixels[y][x][c] - refs[i][c]);
                if (e > worst[c])
                    worst[c] = e;
                if (e)
                    diffs[c]++;
            }
        }
    printf(
        "{\"t0\":%lld,\"t1\":%lld,\"renderer\":\"%s\",\"uniformity\":%d,\"worst\":[%d,%d,%d,%d],\"differing\":[%d,%d,%d,%d],\"samples\":\"",
        start, end, gpu, uniformity, worst[0], worst[1], worst[2], worst[3], diffs[0], diffs[1],
        diffs[2], diffs[3]);
    for (unsigned y = 0; y < W; y += T)
        for (unsigned x = 0; x < W; x += T)
            for (unsigned c = 0; c < 4; c++)
                printf("%02x", pixels[y][x][c]);
    puts("\"}");
    glXMakeCurrent(d, None, NULL);
    glXDestroyContext(d, ctx);
    XDestroyWindow(d, w);
    XCloseDisplay(d);
    return 0;
}
