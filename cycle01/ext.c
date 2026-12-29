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
/* Diagnostic OpenArena opengl1 process only. Count the level-zero channel
 * sizes of named 2D textures; do not read or retain any texture contents. */
static void inventory(FILE *f)
{
    GLint saved = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &saved);
    struct layout {
        int r, g, b, a;
        unsigned count;
        unsigned long long texels;
    };
    struct layout bins[32] = {0};
    unsigned used = 0;
    struct storage {
        GLint fmt, compressed;
        unsigned count;
        unsigned long long texels, nbytes;
    } sizes[32] = {0};
    unsigned formats = 0;
    for (GLuint i = 1; i <= 8192; i++) {
        if (!glIsTexture(i))
            continue;
        glBindTexture(GL_TEXTURE_2D, i);
        if (glGetError() != GL_NO_ERROR)
            abort();
        GLint w = 0, h = 0, v[4] = {0};
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        if (!w || !h)
            continue;
        GLint fmt = 0, comp = 0, bytes = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &fmt);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED, &comp);
        if (comp)
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &bytes);
        unsigned k = 0;
        while (k < formats && (sizes[k].fmt != fmt || sizes[k].compressed != comp))
            ++k;
        if (k == formats) {
            if (formats == 32)
                abort();
            sizes[formats++] = (struct storage){fmt, comp, 0, 0, 0};
        }
        sizes[k].count++;
        sizes[k].texels += (unsigned long long)w * h;
        sizes[k].nbytes += bytes;
        GLenum q[4] = {GL_TEXTURE_RED_SIZE, GL_TEXTURE_GREEN_SIZE, GL_TEXTURE_BLUE_SIZE,
                       GL_TEXTURE_ALPHA_SIZE};
        for (int c = 0; c < 4; c++)
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, q[c], &v[c]);
        unsigned j = 0;
        for (; j < used; j++)
            if (bins[j].r == v[0] && bins[j].g == v[1] && bins[j].b == v[2] && bins[j].a == v[3])
                break;
        if (j == used) {
            if (used >= 32)
                abort();
            bins[used++] = (struct layout){v[0], v[1], v[2], v[3], 0, 0};
        }
        bins[j].count++;
        bins[j].texels += (unsigned long long)w * h;
    }
    glBindTexture(GL_TEXTURE_2D, saved);
    if (glGetError() != GL_NO_ERROR)
        abort();
    for (unsigned k = 0; k < formats; k++) {
        struct storage s = sizes[k];
        fprintf(f, "B %d %d %u %llu %llu\n", s.fmt, s.compressed, s.count, s.texels, s.nbytes);
    }
    for (unsigned j = 0; j < used; j++) {
        struct layout s = bins[j];
        fprintf(f, "T %d %d %d %d %u %llu\n", s.r, s.g, s.b, s.a, s.count, s.texels);
    }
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
    if (f && frame == 850 && getenv("PB_TEX_INFO"))
        inventory(f);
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
