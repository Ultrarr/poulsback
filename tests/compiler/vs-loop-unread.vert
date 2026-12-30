#version 120
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT

// Twelve vectors carried by a loop, of each only the first component read outside it: the other
// 36 only feed themselves, and with them the program does not fit the 48 temporaries.
// vertex-instructions-at-most 113
uniform vec4 step[12];
uniform vec4 rounds;
attribute vec4 position;
attribute vec4 normal;
varying vec4 color;
void main()
{
    vec4 a[12];
    a[0] = position, a[1] = normal, a[2] = position + normal, a[3] = position - normal;
    a[4] = position * normal, a[5] = position * 0.5, a[6] = normal * 0.5, a[7] = a[2] * 0.5;
    a[8] = a[3] * 0.5, a[9] = a[4] * 0.5, a[10] = a[2] * a[3], a[11] = a[4] * a[2];
    for (float i = 0.0; i < rounds.x; i += 1.0) {
        a[0] = a[0].xzwy * step[0], a[1] = a[1].xzwy * step[1], a[2] = a[2].xzwy * step[2];
        a[3] = a[3].xzwy * step[3], a[4] = a[4].xzwy * step[4], a[5] = a[5].xzwy * step[5];
        a[6] = a[6].xzwy * step[6], a[7] = a[7].xzwy * step[7], a[8] = a[8].xzwy * step[8];
        a[9] = a[9].xzwy * step[9], a[10] = a[10].xzwy * step[10], a[11] = a[11].xzwy * step[11];
    }
    gl_Position = vec4(a[0].x, a[1].x, a[2].x, a[3].x);
    color = vec4(a[4].x, a[5].x, a[6].x, a[7].x) + vec4(a[8].x, a[9].x, a[10].x, a[11].x);
}
