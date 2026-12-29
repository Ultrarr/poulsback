/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 */
/* Correctness only. Reuse the GLSL program, readback allocation and timing
 * helpers. */
#define main cut_entry
#include "cut.c"
#undef main

static uint32_t state;
static unsigned next_u(unsigned n) {
  state = 1664525u * state + 1013904223u;
  return (state >> 8) % n;
}
static void draw_shape(GLenum what, int k, int size) {
  const float a = 1.0f - (k % 3) * .01f;
  const float b = (k % 2) ? 1.49f : 7.0f;
  float coords[][8] = {{-a, -a, a, a, a, -a, -a, a},
                       {-b, -a, b, -a, -a, b, -a, -b},
                       {-b, -b, b, -b, 0, b, 0, 0},
                       {-1, -1, 1, -1, -1, 1, 1, 1}};
  const int row = what == GL_POINTS      ? 0
                  : what == GL_LINES     ? 1
                  : what == GL_TRIANGLES ? 2
                                         : 3;
  glLineWidth((float)size);
  glPointSize((float)size);
  memcpy(v, coords[row], sizeof(v));
  glDrawArrays(what, 0, what == GL_TRIANGLES ? 3 : 4);
}
static unsigned probe(int k, int size, GLenum what, int stencil,
                      uint32_t *sum) {
  int a = 3 + next_u(W / 3), b = 3 + next_u(H / 3);
  int x = next_u(W - a + 1), y = next_u(H - b + 1);
  if (k % 5 == 0)
    x = 0;
  if (k % 5 == 1)
    y = H - b;
  if (k % 5 == 2)
    x = W - a;
  if (k % 5 == 3)
    y = 0;
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glStencilMask(255);
  glClearColor(0, 0, 0, 1);
  glClearStencil(0);
  glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  glViewport(0, 0, W, H);
  glUniform4f(color_loc, 0, 0, 0, 1);
  draw_shape(GL_TRIANGLE_STRIP, k, 1);
  glViewport(x, y, a, b);
  glScissor(x, y, a, b);
  glEnable(GL_SCISSOR_TEST);
  if (stencil) {
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 255);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
  }
  glUniform4f(color_loc, 1, 0, 0, 1);
  draw_shape(what, k, size);
  if (stencil) {
    glStencilFunc(GL_EQUAL, 1, 255);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glUniform4f(color_loc, 0, 1, 0, 1);
    draw_shape(GL_TRIANGLE_STRIP, k, 1);
    glDisable(GL_STENCIL_TEST);
  }
  /* Force a full-width restore, keep the tested colours by adding only blue. */
  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, W, H);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glUniform4f(color_loc, 0, 0, 1, 0);
  draw_shape(GL_TRIANGLE_STRIP, k, 1);
  glDisable(GL_BLEND);
  glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, result);
  assert(glGetError() == GL_NO_ERROR);
  unsigned marked = 0;
  uint32_t h = 2166136261u;
  for (int j = 0; j < H; j++)
    for (int i = 0; i < W; i++) {
      GLubyte *p = result + 4 * (W * j + i);
      assert(p[2] == 255 && p[3] == 255 && p[!stencil] == 0);
      if (p[stencil]) {
        assert(p[stencil] == 255);
        if (i < x || i >= x + a || j < y || j >= y + b) {
          fprintf(stderr, "outside %d at %d %d, expected %d %d %d %d\n", k, i,
                  j, x, y, a, b);
          exit(3);
        }
        marked++;
      }
      h = (h ^ p[stencil]) * 16777619u;
    }
  *sum = h;
  return marked;
}
int main(int argc, char **argv) {
  assert(argc == 8);
  W = atoi(argv[2]);
  H = atoi(argv[3]);
  scene = argv[4];
  int width = atoi(argv[5]);
  int seed = atoi(argv[7]);
  assert(!strcmp(argv[1], "rgba8") && W >= 256 && W <= 1024 && H >= 256 &&
         H <= 768 && seed > 0);
  assert(width > 0 && width <= 16);
  state = seed;
  int st = scene[0] == 's';
  GLenum what = scene[1] == 'p'   ? GL_POINTS
                : scene[1] == 'l' ? GL_LINES
                                  : GL_TRIANGLES;
  d = XOpenDisplay(NULL);
  assert(d);
  int s = DefaultScreen(d);
  int opts[] = {GLX_RGBA,
                GLX_DOUBLEBUFFER,
                GLX_RED_SIZE,
                8,
                GLX_GREEN_SIZE,
                8,
                GLX_BLUE_SIZE,
                8,
                None};
  XVisualInfo *vi = glXChooseVisual(d, s, opts);
  assert(vi);
  Window root = RootWindow(d, s);
  XSetWindowAttributes attr = {
      .colormap = XCreateColormap(d, root, vi->visual, AllocNone)};
  w = XCreateWindow(d, root, 0, 0, W, H, 0, vi->depth, InputOutput, vi->visual,
                    CWColormap, &attr);
  GLXContext ctx = glXCreateContext(d, vi, NULL, True);
  assert(ctx && glXIsDirect(d, ctx) && glXMakeCurrent(d, w, ctx));
  const char *gpu = (const char *)glGetString(GL_RENDERER);
  assert(gpu && strstr(gpu, "SGX535"));
  glGenFramebuffers(1, fb);
  glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
  glGenRenderbuffers(1, rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_RENDERBUFFER, rb[0]);
  glGenRenderbuffers(1, depth);
  glBindRenderbuffer(GL_RENDERBUFFER, depth[0]);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                            GL_RENDERBUFFER, depth[0]);
  assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
  int sb;
  glGetIntegerv(GL_STENCIL_BITS, &sb);
  assert(sb == 8);
  setup_draw();
  enum { N = 48 };
  uint32_t sums[N];
  unsigned hits[N];
  unsigned total = 0;
  long long start = ns();
  for (int k = 0; k < N; k++) {
    hits[k] = probe(k, width, what, st, &sums[k]);
    total += hits[k];
  }
  long long end = ns();
  assert(total > 0 && end > start);
  printf("{\"t0\":%lld,\"t1\":%lld,\"frames\":%d,\"ms\":%.8f,\"renderer\":\"%"
         "s\",\"stencil_bits\":%d,\"coverage\":[",
         start, end, N, (end - start) / 1e6 / N, gpu, sb);
  for (int k = 0; k < N; k++)
    printf("%s[%u,%u]", k ? "," : "", hits[k], sums[k]);
  printf("]}\n");
  fflush(stdout);
  free(ref);
  free(result);
  glXMakeCurrent(d, None, NULL);
  glXDestroyContext(d, ctx);
  XDestroyWindow(d, w);
  XCloseDisplay(d);
  return 0;
}
