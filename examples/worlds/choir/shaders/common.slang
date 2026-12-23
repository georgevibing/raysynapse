// SPDX-License-Identifier: MIT
// Shared by the shaders of the choir. parameters: x = angle in the loop, y = light in the planet,
// z = share of daylight, w = own to each shader.
static const float TAU = 6.2831853;
static const float3 SUN = float3(.2637, .9420, -.2072); // The way to the sun, as toSun in layout.hpp.
static const float2 OPENING = float2(1.37, 10.38);     // The hole in the vault.

float hash(float3 p) {
    p = frac(p * .1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}
float noise(float3 p) {
    float3 i = floor(p), f = frac(p);
    f = f * f * (3 - 2 * f);
    return lerp(lerp(lerp(hash(i), hash(i + float3(1, 0, 0)), f.x), lerp(hash(i + float3(0, 1, 0)), hash(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(hash(i + float3(0, 0, 1)), hash(i + float3(1, 0, 1)), f.x), lerp(hash(i + float3(0, 1, 1)), hash(i + 1), f.x), f.y), f.z);
}
// Light that the moving water gathers. Broad and soft, from 0 to 1 with a mean near .4. Closes after one loop.
float gathered(float2 p, float angle) {
    float2 q = p * 1.35;
    q += .42 * float2(sin(q.y * 1.7 + 2 * angle), cos(q.x * 1.5 - 3 * angle));
    float a = sin(q.x + 2 * angle) + sin(q.y * 1.13 - 2 * angle) + sin((q.x + q.y) * .77 + 3 * angle);
    float2 r = p * 2.9 + .5 * float2(cos(q.y * 2.1 - 2 * angle), sin(q.x * 1.9 + 2 * angle));
    float b = sin(r.x * .8 - r.y * .6 + 3 * angle) + sin(r.x * .5 + r.y * .9 - 2 * angle);
    float ridge = 1 - abs(a) * .5;
    float fine = 1 - abs(b) * .6;
    return saturate(.25 + .45 * ridge * ridge * step(0, ridge) + .35 * saturate(fine) * saturate(fine));
}
// Light on the floor below waves, as real lenses make it: soft in most places, with a few sharp folds. About
// .65 on average and up to 6. Follows the light back through the surface, then sees how much it was squeezed.
float folds(float2 p, float angle) {
    static const float4 kx = float4(1.9, -1.2, 3.1, -3.6), ky = float4(.7, 2.3, -2.2, -2.9), high = float4(.098, .069, .032, .023), turns = float4(2, -3, 4, -5);
    float4 own = turns * angle + kx * 2.1, slope = cos(p.x * kx + p.y * ky + own) * high;
    float2 q = p - float2(dot(slope, kx), dot(slope, ky));
    slope = cos(q.x * kx + q.y * ky + own) * high;
    q = p - float2(dot(slope, kx), dot(slope, ky));
    float4 bend = sin(q.x * kx + q.y * ky + own) * high;
    float cross = dot(bend, kx * ky);
    return 1 / (abs((1 - dot(bend, kx * kx)) * (1 - dot(bend, ky * ky)) - cross * cross) + .16);
}
// How much sun falls through the broken vault to a drowned point, from 0 to 1. Waves blur the edge and move it.
float shaft(float3 p, float angle, float soft = .44) {
    float2 q = p.xz + SUN.xz / SUN.y * (14.5 - p.y * .75);
    q += .16 * float2(sin(p.z * 2.1 + 3 * angle), cos(p.x * 2.3 - 2 * angle)) + .07 * float2(sin(p.z * 6.1 - 4 * angle), cos(p.x * 5.3 + 5 * angle));
    float d = distance(q, OPENING) / 2.35 + .30 * (noise(float3(q * 1.4, 2)) - .5);
    return smoothstep(.92 + .5 * soft, .92 - .5 * soft, d);
}
// The clear water in the middle of the nave takes most of the light from above.
float nave(float3 p) { return smoothstep(5.2, 1.2, abs(p.x)); }
// Where the sun beam stands: nearest distance of a ray to its middle line, or a large number.
float beam(float3 from, float3 way) {
    float3 to = float3(OPENING.x, 14.5, OPENING.y) - from, side = cross(way, SUN);
    float s = dot(side, side), along = dot(cross(to, SUN), side) / s, height = from.y + way.y * along;
    return along > 0 && height > 0 && height < 14.5 ? abs(dot(to, side)) * rsqrt(s) : 100;
}
// Colour of something below the surface at Y = 0, seen from above: the way back through the water
// takes red first, and the water adds its own turquoise.
float3 drowned(float3 light, float3 position, float3 view, float exposure, float angle) {
    float deep = max(0, -position.y);
    float bent = sqrt(1 - (1 - view.y * view.y) / 1.777);
    float path = deep / max(bent, .3);
    // Light went down through the water before it comes back.
    float3 left = exp(-(path + .8 * deep) * float3(.75, .140, .120));
    float3 own = float3(.003, .115, .130) * exposure * (1 + 4.5 * shaft(position * float3(1, .5, 1), angle) * max(0, 1 - 1.95 * (1 - exposure))) * (.35 + .65 * nave(position));
    return light * left + own * (1 - exp(-path * .7));
}
