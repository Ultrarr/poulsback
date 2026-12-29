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
static int W, H, side, loop, zbits;
static const char *scene, *target;
static Display *d;
static Window w;
static GLuint program;
static int packed;
static int sx, sy, mag, dual, split;
static GLfloat coord[8];
static GLfloat v[8];

static int rt(const char *id) { return !strcmp(target, id); }
static long long ns(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
}
static GLuint shader(GLenum type, const char *s) {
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

/* Same 1024-square backing texture, different magnification. Each output
 * block is always 16x16 pixels. Only the number of texels used for a block
 * changes. Scale either direction independently or both at once. */
static int pattern(unsigned x, unsigned y, int c) {
  /* Blue repeats every 8x8 cells to fit the smallest lightmap. */
  if (c == 2) { x &= 7; y &= 7; }
  x &= 63;
  y &= 63;
  unsigned seed = ((x + 13) * (y + 37) * 17 + x * 13 + y * 71);
  return (seed >> (3 + c * 2)) & 1u;
}
static void setup_draw(void) {
  glDisable(GL_DITHER);
  program = glCreateProgram();
  const char *vs = "#version 120\nattribute vec2 uv;varying vec2 tc;void "
                   "main(){tc=uv;gl_Position=gl_Vertex;}";
  const char *fs = "#version 120\nvarying vec2 tc;uniform sampler2D tex;void "
                   "main(){gl_FragColor=texture2D(tex,tc);}";
  if (dual) {
    vs = "#version 120\nattribute vec2 uv,uv2; varying vec2 tc,tc2; void "
         "main(){tc=uv;tc2=uv2;gl_Position=gl_Vertex;}";
    fs = "#version 120\nvarying vec2 tc,tc2; uniform sampler2D tex,tex2; void "
         "main(){gl_FragColor=texture2D(tex,tc)*texture2D(tex2,tc2);}";
    glBindAttribLocation(program, 2, "uv2");
  }
  glAttachShader(program, shader(GL_VERTEX_SHADER, vs));
  glAttachShader(program, shader(GL_FRAGMENT_SHADER, fs));
  glBindAttribLocation(program, 1, "uv");
  glLinkProgram(program);
  int ok;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  assert(ok);
  glUseProgram(program);
  GLubyte *data = malloc(side * side * 4);
  assert(data);
  for (int y = 0; y < side; y++)
    for (int x = 0; x < side; x++) {
      GLubyte *p = data + 4 * (y * side + x);
      for (int k = 0; k < 3; k++)
        p[k] = 255 * pattern(x * sx / 16, y * sy / 16, k);
      if (split || dual)
        p[2] = 255;
      p[3] = 255;
    }
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  /* 16 / factor is a multiple of four, so one opaque RGB565 endpoint
   * per 4x4 block suffices. Every selector is zero. The alpha endpoint
   * in DXT5 is 255. Compare the exact same output, including at 1:1. */
  int bc = strchr("rad", scene[2]) != NULL;
  if (bc) {
    int bytes = scene[2] == 'd' ? 16 : 8;
    GLenum fmt = scene[2] == 'r' ? GL_COMPRESSED_RGB_S3TC_DXT1_EXT :
                 scene[2] == 'a' ? GL_COMPRESSED_RGBA_S3TC_DXT1_EXT :
                                   GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
    int size = side * side / 16 * bytes;
    GLubyte *blocks = calloc(size, 1);
    assert(blocks);
    for (int y = 0; y < side; y += 4)
      for (int x = 0; x < side; x += 4) {
        GLubyte *p = data + 4 * (y * side + x);
        GLubyte *dst = blocks + ((y / 4) * (side / 4) + x / 4) * bytes;
        if (bytes == 16) {
          dst[0] = 255;
          dst += 8;
        }
        unsigned c = ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3);
        dst[0] = c & 255;
        dst[1] = c >> 8;
      }
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, fmt, side, side, 0, size, blocks);
    free(blocks);
    GLint actual = 0, compressed = 0, storage = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &actual);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED, &compressed);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &storage);
    assert(!glGetError() && (GLenum)actual == fmt && compressed && storage == size);
  } else {
    glTexImage2D(GL_TEXTURE_2D, 0, packed ? GL_RGB565 : GL_RGBA8, side, side, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, data);
  }
  free(data);
  int channels[] = {GL_TEXTURE_RED_SIZE, GL_TEXTURE_GREEN_SIZE,
                    GL_TEXTURE_BLUE_SIZE, GL_TEXTURE_ALPHA_SIZE};
  int expected[] = {5, 6, 5, 0};
  for (int k = 0; !bc && k < 4; k++) {
    int b = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, channels[k], &b);
    assert(b == (packed ? expected[k] : 8));
  }
  int u = glGetUniformLocation(program, "tex");
  assert(u >= 0);
  glUniform1i(u, 0);
  static GLfloat points[] = {-1, -1, 1, -1, -1, 1, 1, 1};
  for (int j = 0; j < 4; j++) {
    v[2 * j] = ((j % 2) * W) / (float)(side * sx);
    v[2 * j + 1] = ((j / 2) * H) / (float)(side * sy);
  }
  glVertexPointer(2, GL_FLOAT, 0, points);
  glEnableClientState(GL_VERTEX_ARRAY);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, v);
  glEnableVertexAttribArray(1);
  if (split || dual) {
    /* 1st texture supplies R/G. 2nd supplies B. The single-layer reference
     * has all three. All draw paths must reproduce identical 8-bit RGB. */
    int dim = scene[3] == 's' ? 128 : 1024;
    for (int j = 0; j < 4; j++) {
      coord[2*j] = ((j%2)*W) / (float)(dim * mag);
      coord[2*j+1] = ((j/2)*H) / (float)(dim * mag);
    }
    GLubyte *light = malloc(dim * dim * 4);
    assert(light);
    for (int y=0; y<dim; ++y)
      for (int x=0; x<dim; ++x) {
        GLubyte *p = light + 4 * (y*dim + x);
        p[0] = p[1] = p[3] = 255;
        p[2] = 255 * pattern(x*mag/16, y*mag/16, 2);
      }
    glActiveTexture(GL_TEXTURE1);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    int narrow = scene[1] == '4';
    glTexImage2D(GL_TEXTURE_2D, 0, narrow ? GL_RGB565 : GL_RGBA8, dim, dim, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, light);
    free(light);
    for (int k=0; k<4; ++k) {
      GLint actual = 0;
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, channels[k], &actual);
      assert(actual == (narrow ? expected[k] : 8));
    }
    glActiveTexture(GL_TEXTURE0);
    if (dual) {
      GLint second = glGetUniformLocation(program, "tex2");
      assert(second >= 0);
      glUniform1i(second, 1);
      glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, coord);
      glEnableVertexAttribArray(2);
    }
    if (split)
      glBlendFunc(GL_DST_COLOR, GL_ZERO);
  }
  glViewport(0, 0, W, H);
  assert(!glGetError());
}
static int paint(int i, int check) {
  glClearColor((i & 255) / 255.f, .12f, .26f, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  if (split) {
    glEnable(GL_BLEND);
    GLint u = glGetUniformLocation(program, "tex");
    glUniform1i(u, 1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, coord);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
    glUniform1i(u, 0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, v);
  }
  if (!check)
    return 0;
  int worst = 0;
  GLubyte *pixels = malloc(W * H * 4);
  assert(pixels);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  assert(!glGetError());
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      for (int k = 0; k < 3; k++) {
        int n = pattern(x / 16, y / 16, k);

        int wanted = 255 * n;
        int error = abs((int)pixels[4 * (y * W + x) + k] - wanted);
        if (error > worst)
          worst = error;
        if (error > 0) {
          fprintf(stderr,
                  "invalid %s side=%d x=%d y=%d c=%d got %u wanted %d\n", scene,
                  side, x, y, k, pixels[4 * (y * W + x) + k], wanted);
          exit(3);
        }
      }
  free(pixels);
  return worst;
}
static void pass(int i) {
  paint(i, 0);
  glXSwapBuffers(d, w);
}
static double cpu_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
int main(int argc, char **argv) {
  if (argc != 8) {
    fprintf(stderr,
            "texreuse window width height scene factor duration_ms zero\n");
    return 2;
  }
  target = argv[1];
  W = atoi(argv[2]);
  H = atoi(argv[3]);
  scene = argv[4];
  side = 1024;
  int factor = atoi(argv[5]);
  int length = atoi(argv[6]);
  loop = atoi(argv[7]);
  assert(rt("window") && W == 1600 && H == 768 && factor >= 1 && factor <= 16 &&
         !(factor & (factor - 1)) && length >= 1000 && length <= 30000 &&
         loop == 0);
  /* pass count, secondary format, primary format, secondary size */
  assert(strlen(scene) == 4 && strchr("sdp", scene[0]) && strchr("84", scene[1]) &&
         strchr("84r", scene[2]) && strchr("sl", scene[3]));
  dual = scene[0] == 'd';
  split = scene[0] == 'p';
  sx = sy = 1;
  mag = factor;
  packed = scene[2] == '4';
  d = XOpenDisplay(NULL);
  assert(d);
  int s = DefaultScreen(d);
  assert((DisplayWidth(d, s) == W && DisplayHeight(d, s) == H));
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
                need_z ? 24 : 0,
                None};
  XVisualInfo *vi = glXChooseVisual(d, s, opts);
  assert(vi && vi->depth == 24);
  Window root = RootWindow(d, s);
  XSetWindowAttributes attr = {
      .colormap = XCreateColormap(d, root, vi->visual, AllocNone),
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
        (PFNGLXSWAPINTERVALEXTPROC)glXGetProcAddress(
            (const GLubyte *)"glXSwapIntervalEXT");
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
  printf("{\"t0\":%lld,\"t1\":%lld,\"warm\":%d,\"frames\":%d,\"ms\":%.6f,\"cpu_"
         "ms\":%.5f,\"rss_kb\":%ld,\"err\":[%d,%d],\"bits\":[%d,%d,%d,%d],"
         "\"z\":%d,\"renderer\":\"%s\"}\n",
         start, end, i, n, (end - start) / 1e6 / n, cpu / n, usage.ru_maxrss,
         error0, error1, bits[0], bits[1], bits[2], bits[3], zbits, gpu);
  fflush(stdout);
  glXMakeCurrent(d, None, NULL);
  glXDestroyContext(d, ctx);
  XDestroyWindow(d, w);
  XCloseDisplay(d);
  return 0;
}
