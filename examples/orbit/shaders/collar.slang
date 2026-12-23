// SPDX-License-Identifier: MIT
// Where something floats: shade under its waterline, a thin broken line of foam and ripples that
// run outward. Drawn on a flat square of side 2.
//
// parameters: x = seconds, y = waterline radius as a part of the square, z = strength, w = phase, plus ten times the light of a
// lamp above it, plus a thousand times the glow of a mine about to go off.
#include "sea.slang"

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float2 q = i.uv * 2 - 1;
    float r = length(q), t = i.parameters.x, hull = i.parameters.y;
    float lace = orm.Sample(wrap, i.position.xz * .37 + float2(.02, -.013) * t).r;
    float code = floor(i.parameters.w), alarm = floor(code / 100) * .1, lamp = fmod(code, 100) * .1, out1 = frac(t * .42 + frac(i.parameters.w)), out2 = frac(out1 + .5);
    float a = exp(-square1((r - hull - out1 * (.92 - hull)) / .022)) * square1(1 - out1) * smoothstep(0, .1, out1);
    float b = exp(-square1((r - hull - out2 * (.92 - hull)) / .022)) * square1(1 - out2) * smoothstep(0, .1, out2);
    float ripple = (a + b) * (.55 + .45 * lace);
    float edge = exp(-square1((r - hull - .015) / .028)) * smoothstep(.22, .62, lace);
    float shade = smoothstep(hull + .26, hull - .02, r) * .5;
    float light = saturate(ripple * .62 + edge * .8);
    s.alpha = saturate(light + shade * (1 - light)) * i.parameters.z;
    s.color = lerp(float3(.002, .035, .045), float3(.85, .95, .94), light / max(light + shade * (1 - light), .001));
    float glow = square1(saturate(1 - r)) * smoothstep(hull - .12, hull + .02, r);
    float3 cast = (float3(1, .40, .05) * lamp + float3(.62, .16, 1) * alarm) * glow;
    glow *= lamp + alarm;
    s.normal = float3(0, 1, 0);
    s.roughness = 1;
    // Light adds to the water. Straight alpha needs it divided by the little cover it gets.
    float cover = saturate(s.alpha + glow * .06);
    s.color *= s.alpha / max(cover, .001);
    s.emissive = cast * .95 / max(cover, .02);
    s.alpha = cover;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
