/* SPDX-License-Identifier: MIT
 * Record only aggregate RGB differences, without retaining any snapshots. */
#include <stdint.h>
#include <stdlib.h>
void pixel_delta(const unsigned char *a, const unsigned char *b, int width, int height,
                 uint64_t *out)
{
    unsigned bad = 0, max = 0, strong = 0, x0 = width, y0 = height, x1 = 0, y1 = 0;
    uint64_t sum = 0, square = 0;
    for (int i = 0; i < width * height; ++i) {
        unsigned peak = 0;
        for (int k = 0; k < 3; ++k) {
            int d = abs((int)a[3 * i + k] - (int)b[3 * i + k]);
            if ((unsigned)d > peak)
                peak = d;
            sum += d;
            square += d * d;
        }
        if (!peak)
            continue;
        ++bad;
        strong += peak > 4;
        if (peak > max)
            max = peak;
        unsigned x = i % width, y = i / width;
        if (x < x0)
            x0 = x;
        if (x > x1)
            x1 = x;
        if (y < y0)
            y0 = y;
        if (y > y1)
            y1 = y;
    }
    out[0] = bad;
    out[1] = strong;
    out[2] = max;
    out[3] = sum;
    out[4] = square;
    out[5] = x0;
    out[6] = y0;
    out[7] = x1;
    out[8] = y1;
}
