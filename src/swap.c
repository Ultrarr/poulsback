/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 */
/* SDL2 diagnostic for our private benchmark process only. Retain aggregate
 * colour statistics and a checksum, never textures or screenshots. */
#define _GNU_SOURCE
#include <GL/gl.h>
#include "profile.h"
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
typedef struct SDL_Window SDL_Window;
typedef void (*swap_fn)(SDL_Window *);
typedef void (*size_fn)(SDL_Window *, int *, int *);

static long long ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}
static void summary(FILE *f, SDL_Window *window, unsigned index)
{
    int w = 0, h = 0, pack = 0, fb = 0;
    size_fn size = (size_fn)dlsym(RTLD_NEXT, "SDL_GL_GetDrawableSize");
    if (!size)
        return;
    size(window, &w, &h);
    if (w < 64 || h < 64 || w > 2048 || h > 1200)
        return;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    if (pack || fb)
        return;
    size_t count = (size_t)w * h;
    unsigned char *img = calloc(count, 4);
    if (!img)
        return;
    glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
    glPushAttrib(GL_PIXEL_MODE_BIT);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, img);
    glPopAttrib();
    glPopClientAttrib();
    unsigned sum[3] = {0}, bright = 0, hash = 2166136261u;
    for (size_t i = 0; i < count; i++) {
        unsigned v = 0;
        for (unsigned c = 0; c < 3; c++) {
            unsigned x = img[4 * i + c];
            sum[c] += x;
            v += x;
            hash = (hash ^ x) * 16777619u;
        }
        bright += v > 24;
    }
    fprintf(f, "C %u %d %d %08x %u %u %u %u\n", index, w, h, hash, sum[0], sum[1], sum[2], bright);
    free(img);
}
void SDL_GL_SwapWindow(SDL_Window *window)
{
    static unsigned frame;
    static FILE *f;
    static swap_fn swap;
    static int readback;
    if (!swap) {
        swap = (swap_fn)dlsym(RTLD_NEXT, "SDL_GL_SwapWindow");
        if (!swap)
            abort();
        const char *path = getenv("PB_SWAP_LOG");
        if (path)
            f = fopen(path, "wx");
        if (f)
            setvbuf(f, NULL, _IOLBF, 0);
        readback = getenv("PB_READBACK") != NULL;
    }
    frame++;
    if (f && getenv("PB_PROFILE_CPU")) {
        if (frame == 200)
            profile_begin(f);
        if (frame == 900)
            profile_end(f);
    }
    if (f && readback &&
        (frame == 80 || frame == 150 || frame == 300 || frame == 500 || frame == 700 ||
         frame == 850))
        summary(f, window, frame);
    long long a = ns();
    swap(window);
    if (f)
        fprintf(f, "S %u %lld %lld\n", frame, a, ns());
}
