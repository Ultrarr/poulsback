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
static int vec3_color, vertex2, uv, steps, texsize, linear, two, dependent, alu_scalar;
static int raw, modulate, light, world, short_tex, plain_dep, scaled;
static int grid, batches, indexed, buffered;
static GLenum prim_mode;
static GLsizei vert_count;
static GLfloat *mesh;
static GLushort *indices;
static void grid_vertices(void)
{
    int g = grid;
    assert(g > 0 && g <= 128 && !(g & (g - 1)) && (!batches || g <= 32));
    int count = indexed ? (g + 1) * (g + 1) : 6 * g * g;
    mesh = malloc((size_t)count * 2 * sizeof(*mesh));
    assert(mesh);
    vert_count = g * g * 6;
    prim_mode = GL_TRIANGLES;
    if (indexed) {
        indices = malloc((size_t)vert_count * sizeof(*indices));
        assert(indices);
        for (int i = 0; i < count; i++) {
            mesh[2 * i] = 2.f * (i % (g + 1)) / g - 1.f;
            mesh[2 * i + 1] = 2.f * (i / (g + 1)) / g - 1.f;
        }
    }
    static const int dx[] = {0, 1, 1, 0, 1, 0}, dy[] = {0, 0, 1, 0, 1, 1};
    for (int y = 0; y < g; y++)
        for (int x = 0; x < g; x++)
            for (int j = 0; j < 6; j++) {
                int n = 6 * (g * y + x) + j;
                if (indexed)
                    indices[n] = (GLushort)((g + 1) * (y + dy[j]) + x + dx[j]);
                else {
                    mesh[n * 2] = 2.f * (x + dx[j]) / g - 1.f;
                    mesh[n * 2 + 1] = 2.f * (y + dy[j]) / g - 1.f;
                }
            }
    if (buffered) {
        GLuint id;
        glGenBuffers(1, &id);
        glBindBuffer(GL_ARRAY_BUFFER, id);
        glBufferData(GL_ARRAY_BUFFER, count * 2 * sizeof(*mesh), mesh, GL_STATIC_DRAW);
        if (indexed) {
            glGenBuffers(1, &id);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, id);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, vert_count * sizeof(*indices), indices,
                         GL_STATIC_DRAW);
        }
    }
    glVertexPointer(2, GL_FLOAT, 0, buffered ? NULL : mesh);
}
static const float mul = 0.975f, offset = 0.012f;
static int power(const char *prefix)
{
    size_t n = strlen(prefix);
    if (strncmp(scene, prefix, n))
        return -1;
    char *stop = NULL;
    long x = strtol(scene + n, &stop, 10);
    assert(*stop == 0 && stop != scene + n && x >= 0 && x <= 2048);
    return (int)x;
}
static void pattern(int x, int y, GLubyte *rgba, int index)
{
    int d = texsize - 1;
    rgba[0] = (GLubyte)(25 + 194 * (index ? y : x) / d);
    rgba[1] = (GLubyte)(15 + 221 * (index ? (d - x) : y) / d);
    rgba[2] = (GLubyte)(24 + 155 * (x + y) / (2 * d));
    rgba[3] = 255;
}
static void textures(void)
{
    GLubyte *data = malloc(4u * texsize * texsize);
    assert(data);
    for (int k = 0; k <= two; k++) {
        for (int y = 0; y < texsize; y++)
            for (int x = 0; x < texsize; x++)
                pattern(x, y, data + 4 * (x + y * texsize), k);
        GLuint tex;
        glActiveTexture(GL_TEXTURE0 + k);
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, short_tex ? GL_RGB565 : GL_RGBA8, texsize, texsize, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, data);
        int loc = glGetUniformLocation(program, k ? "tex1" : "tex0");
        assert(loc >= 0);
        glUniform1i(loc, k);
    }
    glActiveTexture(GL_TEXTURE0);
    free(data);
}
static void scene_params(void)
{
    vertex2 = is("old") || is("xy4");
    vec3_color = is("old") || is("xyz3");
    steps = power("mad");
    if (steps < 0) {
        steps = power("scalar");
        alu_scalar = steps >= 0;
    }
    assert(steps <= 64);
    texsize = power("nearest");
    if (texsize < 0) {
        texsize = power("linear");
        linear = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("dual");
        two = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("dependent");
        two = dependent = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("raw");
        raw = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("filt");
        raw = linear = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("small");
        raw = short_tex = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("tint");
        modulate = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("light");
        light = two = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("world");
        world = light = two = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("chain");
        plain_dep = dependent = two = texsize >= 0;
    }
    if (texsize < 0) {
        texsize = power("scaled");
        scaled = texsize >= 0;
    }
    grid = power("grid");
    if (grid < 0) {
        grid = power("vbo");
        buffered = grid > 0;
    }
    if (grid < 0) {
        grid = power("idx");
        buffered = indexed = grid > 0;
    }
    if (grid < 0) {
        grid = power("calls");
        buffered = batches = grid > 0;
    }
    if (grid > 0)
        assert(layers == 1);
    if (texsize >= 0)
        assert(texsize >= 4 && !(texsize & (texsize - 1)));
    uv = steps >= 0 || texsize > 0;
    if (uv)
        assert(layers == 1);
}
static GLuint fragment(void)
{
    const char *head = "#version 120\n";
    if (fixed)
        return shader(GL_FRAGMENT_SHADER,
                      "#version 120\nvoid main(){gl_FragColor=vec4(0.25,0.50,0.75,1.0);}");
    if (vec3_color)
        return shader(GL_FRAGMENT_SHADER,
                      "#version 120\nuniform vec3 col;void main(){gl_FragColor=vec4(col,1.0);}");
    if (!uv)
        return shader(GL_FRAGMENT_SHADER,
                      "#version 120\nuniform vec4 col;void main(){gl_FragColor=col;}");
    char fs[4096];
    snprintf(fs, sizeof(fs),
             "%s varying vec2 tc; uniform vec4 col; uniform sampler2D tex0,tex1; void main(){",
             head);
    if (texsize > 0) {
        strcat(fs, "vec4 first=texture2D(tex0,tc);");
        if (raw)
            strcat(fs, "gl_FragColor=first;}");
        else if (modulate)
            strcat(fs, "gl_FragColor=first*col;}");
        else if (scaled)
            strcat(fs, "gl_FragColor=first*col*2.0;}");
        else if (light)
            strcat(fs, world ? "gl_FragColor=first*texture2D(tex1,tc)*2.0;}"
                             : "gl_FragColor=first*texture2D(tex1,tc);}");
        else if (plain_dep)
            strcat(fs, "gl_FragColor=texture2D(tex1,first.xy);}");
        else {
            if (two)
                strcat(fs, dependent ? "vec4 p=texture2D(tex1,first.xy);"
                                     : "vec4 p=(first+texture2D(tex1,tc))*0.5;");
            else
                strcat(fs, "vec4 p=first;");
            strcat(fs, "gl_FragColor=vec4(p.xy,p.z*col.z,1.0);}");
        }
    } else {
        strcat(fs, "vec2 p=tc;");
        for (int k = 0; k < steps; k++)
            strcat(fs, alu_scalar ? "p.x=p.x*col.x+col.y;" : "p=p*col.x+col.y;");
        strcat(fs, "gl_FragColor=vec4(p,col.z,1.0);}");
    }
    return shader(GL_FRAGMENT_SHADER, fs);
}
static void expected(int x, int y, float *c)
{
    float u = (x + .5f) / W, vv = (y + .5f) / H;
    if (texsize > 0) {
        GLubyte a[4], b[4];
        pattern((int)(u * texsize), (int)(vv * texsize), a, 0);
        if (two)
            pattern(dependent ? (int)(a[0] * texsize / 255.f) : (int)(u * texsize),
                    dependent ? (int)(a[1] * texsize / 255.f) : (int)(vv * texsize), b, 1);
        for (int k = 0; k < 3; k++) {
            float f = (dependent ? b[k] : two ? (a[k] + b[k]) * .5f : a[k]) / 255.f;
            if (raw || plain_dep)
                c[k] = f;
            else if (modulate || scaled)
                c[k] = fminf(1.f, c[k] * f * (scaled ? 2.f : 1.f));
            else if (light)
                c[k] = fminf(1.f, a[k] * b[k] * (world ? 2.f : 1.f) / (255.f * 255.f));
            else
                c[k] = k == 2 ? c[k] * f : f;
        }
    } else if (steps >= 0) {
        for (int j = 0; j < steps; j++) {
            u = u * mul + offset;
            if (!alu_scalar)
                vv = vv * mul + offset;
        }
        c[0] = u;
        c[1] = vv;
    }
}
static void setup_draw(void)
{
    program = glCreateProgram();
    glAttachShader(
        program,
        shader(
            GL_VERTEX_SHADER,
            uv ? "#version 120\nvarying vec2 tc; void main(){tc=gl_Vertex.xy*0.5+0.5;gl_Position=gl_Vertex;}"
               : "#version 120\nvoid main(){gl_Position=gl_Vertex;}"));
    glAttachShader(program, fragment());
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    assert(ok);
    glUseProgram(program);
    color_loc = glGetUniformLocation(program, "col");
    assert(fixed || raw || light || plain_dep || color_loc >= 0);
    if (texsize > 0)
        textures();
    static const float xy[] = {-1, -1, 3, -1, -1, 3};
    glVertexPointer(vertex2 ? 2 : 3, GL_FLOAT, 0, vertex2 ? xy : v);
    glEnableClientState(GL_VERTEX_ARRAY);
    if (grid > 0)
        grid_vertices();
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
        if (uv) {
            col[0] = mul;
            col[1] = offset;
            col[2] = base;
        }
        if (vec3_color)
            glUniform3fv(color_loc, 1, col);
        else
            glUniform4f(color_loc, col[0], col[1], col[2], alpha_blend ? .5f : 1.f);
        vertices(ztest ? (zreverse ? 1.f - 2 * a : 2 * a - 1.f) : 0.f);
        if (grid < 1)
            glDrawArrays(GL_TRIANGLES, 0, quad ? 6 : 3);
        else if (indexed)
            glDrawElements(prim_mode, vert_count, GL_UNSIGNED_SHORT, NULL);
        else if (batches)
            for (int first = 0; first < vert_count; first += 6)
                glDrawArrays(prim_mode, first, 6);
        else
            glDrawArrays(prim_mode, 0, vert_count);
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
        float wanted[3];
        memcpy(wanted, ref, sizeof(ref));
        expected(points[j][0], points[j][1], wanted);
        GLubyte pixel[4] = {0};
        glReadPixels(points[j][0], points[j][1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        for (int k = 0; k < 3; k++) {
            int diff = abs((int)pixel[k] - (int)lroundf(wanted[k] * 255.f));
            if (diff > maxerr)
                maxerr = diff;
            if (diff > tol) {
                fprintf(stderr, "invalid %s %d,%d channel %d got %d expected %.1f max %d\n", scene,
                        points[j][0], points[j][1], k, pixel[k], wanted[k] * 255, tol);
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
    scene_params();
    assert(grid > 0 || clear || quad || fixed || is("flat") || vertex2 || vec3_color || uv);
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
    if (texsize > 0)
        tol = texsize < 128 ? (linear ? 130 / texsize + 3 : 3) : 4;
    if (short_tex || world || scaled)
        tol += 5;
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
