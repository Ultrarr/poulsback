# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Generate the sparse geometry control from grid.c."""
from pathlib import Path
s = Path('grid.c').read_text()
s = s.replace('v[j] + 1 + 2 *', '(v[j] + 1) * .25f + 2 *')
s = s.replace('v[j+1] + 1 + 2 *', '(v[j+1] + 1) * .25f + 2 *')
s = s.replace('clear = ztest ||', 'clear = layers == 32 || ztest ||')
s = s.replace('col[2] = base;', 'col[2] = base * (0.5f + 0.5f * a);')
s = s.replace('    free(all);', '''    assert(W == 1600 && H == 768 && layers == 32);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int tile = (y / 192) * 8 + x / 200;
            float a = (tile + 1.f) / 33.f;
            float blue = (0.48f + 0.24f * sinf(frame * 0.007f)) * (0.5f + 0.5f * a);
            float wanted[3] = {0, 0, 0};
            if (x % 200 < 50 && y % 192 < 48) {
                expected(x, y, wanted);
                wanted[2] = blue;
            }
            for (int k = 0; k < 3; k++)
                assert(abs((int)all[4 * (y * W + x) + k] -
                           (int)lroundf(wanted[k] * 255.f)) <= tol);
        }
    }
    free(all);''')
a, b = s.index('    int maxerr = 0;'), s.index('    assert(glGetError() == GL_NO_ERROR);')
s = s[:a] + s[b:]
s = s.replace('    return maxerr;', '    return 0;')
s = s[:s.index('    const int points[][2]')] + s[s.index('    float ref[3];'):]
Path('sparse.c').write_text(s)
