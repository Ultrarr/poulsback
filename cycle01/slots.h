/* SPDX-License-Identifier: MIT
 * Experimental OA opengl1 shim for a temporary, offline demo. No image data
 * is collected. Record GL state at indexed draws, independently of Mesa.
 * The optional RGB5 substitution changes precision and is NOT driver policy.
 */
#include <string.h>
static void (*real_image)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void (*real_draw)(GLenum, GLsizei, GLenum, const void *);
static unsigned char tagged[8193], seen[8193];
static unsigned hits[4], indices[4], formats[3], tagged_drawn;
static int measuring;

static void probe_image(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h,
                        GLint border, GLenum format, GLenum type, const void *data)
{
    int kind = internal == 3 ? 0 : internal == GL_RGB ? 1 : internal == GL_RGB8 ? 2 : -1;
    int base = target == GL_TEXTURE_2D && level == 0;
    int match = base && kind >= 0 && w == 128 && h == 128 && !border;
    GLint id = 0;
    if (base && getenv("PB_SLOTS")) {
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &id);
        if (id < 0 || id > 8192)
            abort();
        tagged[id] = match;
        if (match)
            formats[kind]++;
    }
    real_image(target, level, match && getenv("PB_RGB5") ? GL_RGB5 : internal,
               w, h, border, format, type, data);
}

static void probe_draw(GLenum mode, GLsizei n, GLenum type, const void *ptr)
{
    if (measuring) {
        GLint save = 0;
        unsigned mask = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &save);
        for (int j = 0; j < 2; j++) {
            glActiveTexture(GL_TEXTURE0 + j);
            if (glIsEnabled(GL_TEXTURE_2D)) {
                GLint id = 0;
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &id);
                if (id < 0 || id > 8192)
                    abort();
                if (tagged[id]) {
                    mask |= 1u << j;
                    if (!seen[id])
                        tagged_drawn++;
                    seen[id] = 1;
                }
            }
        }
        glActiveTexture(save);
        hits[mask]++;
        indices[mask] += n;
    }
    real_draw(mode, n, type, ptr);
}

void *SDL_GL_GetProcAddress(const char *name)
{
    void *(*get)(const char *) = dlsym(RTLD_NEXT, "SDL_GL_GetProcAddress");
    if (!get)
        abort();
    void *p = get(name);
    if (p && !strcmp(name, "glTexImage2D")) {
        real_image = p;
        return probe_image;
    }
    if (p && !strcmp(name, "glDrawElements") && getenv("PB_SLOTS")) {
        real_draw = p;
        return probe_draw;
    }
    return p;
}

static void slots(FILE *f, unsigned frame)
{
    if (frame == 200 && getenv("PB_SLOTS"))
        measuring = 1;
    if (frame == 900 && measuring) {
        measuring = 0;
        fprintf(f, "U %u %u %u %u", formats[0], formats[1], formats[2], tagged_drawn);
        for (unsigned i = 0; i < 4; i++)
            fprintf(f, " %u %u", hits[i], indices[i]);
        fprintf(f, "\n");
    }
}
