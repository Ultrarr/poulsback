// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
#include "picture.h"
#include "msvdx_cmd.h"

static bool chunk(struct msvdx_cmd_writer *w, uint32_t to, const uint32_t *words, unsigned count)
{
    bool ok = msvdx_cmd_rendec_chunk_begin(w, to);

    while (count--)
        ok = ok && msvdx_cmd_rendec_put(w, *words++);
    return ok && msvdx_cmd_rendec_chunk_end(w);
}
#define CHUNK(to, words) chunk(&w, to, words, sizeof(words) / sizeof((words)[0]))

bool picture_commands(void *commands, uint32_t commands_at, uint32_t stream_at, uint32_t at)
{
    /* the stream, its descriptors and its message, a page each */
    const struct msvdx_cmd_layout layout = {commands, commands_at,     4096, 4096,
                                            8,        PICTURE_MESSAGE, 1};
    const uint32_t mode = 4u << 24 | 1u << 20 | 3u << 16 | 1u << 13 | 1u << 12; /* MPEG-2 */
    const uint32_t luma = at, chroma = at + PICTURE_ROW * 64u, size = 63u << 12 | 63u;
    const uint32_t entropy[] = {0x0b}, geometry[] = {3, 3, 0, 0, 0x13, 1}, map[] = {luma, chroma},
                   frame[] = {size, size, mode, luma, chroma, luma, luma};
    uint32_t references[32];
    struct msvdx_cmd_writer w;

    for (unsigned i = 0; i < 32; i++)
        references[i] = i & 1u ? chroma : luma;
    return msvdx_cmd_init(&w, &layout) && msvdx_cmd_begin_slice_raw(&w) &&
           msvdx_cmd_bitstream_begin(&w, stream_at, 128, 0, 0) && msvdx_cmd_reg_begin(&w, 0) &&
           msvdx_cmd_reg_put(&w, 0x0480080cu, entropy[0]) &&
           msvdx_cmd_reg_put(&w, 0x04800e0cu, 3u << 1) &&
           msvdx_cmd_reg_put(&w, 0x04800e10u, 0x0001ffffu) &&
           msvdx_cmd_reg_put(&w, 0x04800e14u, 1u << 16) && msvdx_cmd_reg_end(&w) &&
           msvdx_cmd_rendec_begin(&w) && CHUNK(0x0810, entropy) && CHUNK(0x0e50, geometry) &&
           CHUNK(0x1000, frame) && CHUNK(0x1028, map) && CHUNK(0x1100, references) &&
           msvdx_cmd_rendec_end(&w) && msvdx_cmd_end_slice(&w, 1, mode, 0, 0x0303, 0) &&
           msvdx_cmd_finalize_picture(&w, true) == 1;
}

bool picture_painted(const void *picture)
{
    const uint8_t *y = picture, *uv = y + PICTURE_ROW * 64u;
    const unsigned first = y[0] - 48u;

    for (unsigned i = 0; i < 64u * 64u; i++)
        if (y[i / 64u * PICTURE_ROW + i % 64u] != 48u + ((first + i / 64u + i % 64u) & 127u))
            return false;
    for (unsigned i = 0; i < 32u * 64u; i++)
        if (uv[i / 64u * PICTURE_ROW + i % 64u] != (i & 1u ? 104u : 160u))
            return false;
    return !y[64] && !y[PICTURE_ROW - 1u] && !uv[64]; /* nothing beside it */
}
