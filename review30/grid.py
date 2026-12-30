# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Generate the tiled and full-screen controls from src/fill2.c in the results tree."""
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
s = s.replace('assert(layers == 1);', 'assert(layers == 1 || layers == 32);')
s = s.replace('quad = is("quad");','quad = 1;')
s = s.replace('        glDrawArrays(GL_TRIANGLES, 0, quad ? 6 : 3);','''        if (layers == 32) {
            for (int j = 0; j < 18; j += 3) {
                v[j] = (v[j] + 1 + 2 * (i % 8)) / 8.f - 1;
                v[j+1] = (v[j+1] + 1 + 2 * (i / 8)) / 4.f - 1;
            }
        }
        glDrawArrays(GL_TRIANGLES, 0, 6);''')
s = s.replace('static int verify(int frame', 'static uint32_t checksum;\nstatic int verify(int frame')
s = s.replace('    paint(frame, ref);','''    paint(frame, ref);
    size_t bytes = (size_t)W * H * 4;
    unsigned char *all = malloc(bytes);
    assert(all);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, all);
    checksum = 2166136261u;
    for (size_t p = 0; p < bytes; p++)
        checksum = (checksum ^ all[p]) * 16777619u;
    free(all);''')
s = s.replace('    int error0 = verify(123, tol);','    int error0 = verify(123, tol);\n    uint32_t first = checksum;')
s = s.replace(r'\"warm\":%d,',r'\"first\":%u,\"last\":%u,\"warm\":%d,').replace('start, end, i, n,','start, end, first, checksum, i, n,')
assert 'first, checksum' in s and 'uint32_t first' in s
Path('grid.c').write_text(s)
