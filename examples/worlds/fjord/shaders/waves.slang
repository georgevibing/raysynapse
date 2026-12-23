// SPDX-License-Identifier: MIT
// The moving water, for the surface itself and for everything that floats. The same numbers stand in ../sea.hpp.
#include "air.slang"

// Direction x and z, turns in one loop, height in metres. The length follows from gravity: k = w * w / 9.81.
static const int SWELLS = 6;
static const float4 SWELL[SWELLS] = {
    float4( .28,  .96,  4, .050), float4(-.35,  .94,  6, .036), float4( .62,  .78,  8, .026),
    float4(-.10,  .99, 11, .017), float4( .81,  .59, 14, .011), float4(-.64,  .77, 17, .008)};

// Height and slope of the water at p. xyz = slope along x, height, slope along z.
float3 swell(float2 p, float t) {
    float3 o = 0;
    for (int i = 0; i < SWELLS; ++i) {
        float w = SWELL[i].z * TAU / LOOP, k = w * w / 9.81;
        float a = dot(SWELL[i].xy, p) * k - w * t + i * 1.7;
        o += float3(SWELL[i].x * k * cos(a), sin(a), SWELL[i].y * k * cos(a)) * SWELL[i].w;
    }
    return o;
}

// ---- What the whale does to the water. The numbers follow timeline.hpp: it comes out at EXIT, moves along WAY while it
// turns over and lands on the line from FALL_A to FALL_B.
static const float2 EXIT = float2(5.4, -22.4), WAY = float2(-.9703, -.2419), FALL_A = float2(1.2, -23.4), FALL_B = float2(-8.8, -25.9), TAIL = float2(12.6, -43);
static const float T_EXIT = 6.62, T_FALL = 9.72;

float after(float t, float start) { return t - start - LOOP * floor((t - start) / LOOP); }
float moved(float s) { s = clamp(s, 0, 3.3); return .9 * s + .145 * s * s; }
float2 toLine(float2 p, float2 a, float2 b) {
    float2 e = b - a;
    return p - a - e * saturate(dot(p - a, e) / max(dot(e, e), 1e-4));
}
// Waves that spread from a blow of the given size, d metres away and s seconds later. In deep water long waves run ahead
// of short ones, which gives the wave number g s s / (4 r r) at the distance r.
float3 spreading(float2 d, float s, float size, float tall) {
    float r = max(length(d), .4), k = 9.81 * s * s / (4 * r * r), q = k * size;
    float a = tall * 2.33 * q * exp(-q * q) / sqrt(1 + .35 * r) * smoothstep(0, .5, s) * (1 - smoothstep(8, 14, s));
    float2 way = d / r;
    return float3(way.x * a * k * sin(k * r), a * cos(k * r), way.y * a * k * sin(k * r));
}
// A rounded hill or hollow of the given width.
float3 hump(float2 d, float wide, float tall) {
    float h = tall * exp(-dot(d, d) / (2 * wide * wide));
    return float3(-d.x * h / (wide * wide), h, -d.y * h / (wide * wide));
}
// A wall of water round the body, at the distance r and as wide as given.
float3 wall(float2 d, float r, float wide, float tall) {
    float l = max(length(d), .05), q = (l - r) / wide, h = tall * exp(-q * q);
    float2 way = -2 * q / wide * h * d / l;
    return float3(way.x, h, way.y);
}
// Height and slope as in swell().
float3 wash(float2 p, float t) {
    float2 fall = toLine(p, FALL_A, FALL_B);
    float s = after(t, T_EXIT), f = after(t, T_FALL), b = after(t, T_EXIT - .5);
    float3 o = spreading(p - EXIT, s, 1.3, .20) + spreading(fall, f, 2.1, .46);
    o += spreading(p - float2(4.4, -29.4), after(t, 13.3), 1.1, .09) + spreading(p - TAIL, after(t, 16.5), .8, .09);
    // The water rises over the head before it breaks through, then slides down.
    o += hump(p - EXIT - WAY * moved(s < 9 ? s : 0), 1.35, .80 * smoothstep(.05, .48, b) * (1 - smoothstep(.62, 1.5, b)));
    o += wall(p - EXIT - WAY * moved(s), 1.9, .75, .34 * smoothstep(.1, .5, s) * (1 - smoothstep(2.6, 3.6, s)));
    // The hollow that the body leaves closes from the sides and throws the water up in the middle.
    float hollow = smoothstep(0, .22, f) * (1 - smoothstep(.35, .95, f)), jet = smoothstep(.70, 1.15, f) * (1 - smoothstep(1.2, 2.1, f));
    return o + hump(fall, 1.5, .70 * jet - .80 * hollow);
}
