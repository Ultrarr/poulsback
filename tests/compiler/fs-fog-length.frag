#version 120
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT

// Fog by the distance to the eye, a length over a range: its square root and reciprocals stay in
// F32, and the blend is the same pair and byte blend as of a fog coordinate. The factor's range
// passes both clamps.
// instructions-at-most 12
uniform sampler2D tex;
uniform vec4 fog_colour;
uniform float range;
varying vec3 eye;

void main()
{
    vec4 c = texture2D(tex, gl_TexCoord[0].xy);
    float f = clamp(1.6 - 1.6 * length(eye) / max(range, 0.5), 0.0, 1.0);
    gl_FragColor = vec4(mix(fog_colour.rgb, c.rgb, f), c.a);
}
