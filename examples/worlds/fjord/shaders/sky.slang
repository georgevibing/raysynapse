// SPDX-License-Identifier: MIT
// The sky on a dome round the eye: stars, the ringed planet and the glow at the horizon.
// Maps: albedo = cloud bands of the planet. parameters.w = time.
#include "air.slang"
static const float3 SUN = float3(-.880, .440, -.170);     // Lights the planet from the left.
static const float3 POLE = float3(-.2360, .9665, .1005);  // Axis of the planet and of its rings.
static const float APPARENT = .2470;                      // Sine of the apparent radius of the planet.

// Three random numbers for a cell, in whole numbers. The brightest stars hang on the last digits, and those of fractions
// differ from card to card.
float3 pick(int3 cell) {
    uint3 v = uint3(cell) * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return float3(v >> 8u) / 16777216;
}

// Stars in one layer: at most one in each cell of a cube round the eye. Few are bright and most are faint, as in the
// real sky, where ten times the light means about a tenth of the number. Their size on the screen stays the same.
float3 stars(float3 d, float3 dx, float3 dy, float cells, float share, float faintest, int seed) {
    float3 a = abs(d);
    float2 uv, ux, uy; int side;
    if (a.x > a.y && a.x > a.z) { uv = d.yz / a.x; ux = dx.yz / a.x; uy = dy.yz / a.x; side = d.x > 0 ? 1 : 2; }
    else if (a.y > a.z) { uv = d.xz / a.y; ux = dx.xz / a.y; uy = dy.xz / a.y; side = d.y > 0 ? 3 : 4; }
    else { uv = d.xy / a.z; ux = dx.xy / a.z; uy = dy.xy / a.z; side = d.z > 0 ? 5 : 6; }
    float2 p = uv * cells, c = floor(p);
    float3 r = pick(int3(int2(c), 16 * seed + side)), q = pick(int3(int2(c), 16 * seed + side + 8));
    float pixel = max(length(ux), length(uy)) * cells;
    float2 away = p - (c + .25 + .5 * r.xy);
    float light = q.x < share ? min(faintest / pow(max(q.y, .0004), .92), 5) : 0;
    float size = (pixel * .42 + .00018 * cells) * (1 + .12 * min(light, 4));
    float3 tone = lerp(lerp(float3(1, .70, .45), float3(1, .95, .88), saturate(q.z * 3)), float3(.66, .80, 1), saturate(q.z * 1.6 - .6));
    return tone * light * exp(-dot(away, away) / (size * size));
}

float ringBand(float r) {
    // Many narrow rings with gaps. r in radii of the planet.
    float x = (r - 1.20) / .56;
    if (x < 0 || x > 1) return 0;
    float fine = value(float2(x * 170, 3)) * .5 + value(float2(x * 61, 9)) * .7 + value(float2(x * 17, 5)) * .6;
    float body = smoothstep(.55, 1.35, fine);
    body *= smoothstep(0, .05, x) * smoothstep(1, .93, x) * (1 - .92 * exp(-square1((x - .64) / .022))) * (1 - .7 * exp(-square1((x - .30) / .012)));
    return saturate(body * (.35 + .65 * smoothstep(.10, .5, x)));
}

float3 planetLight(float3 d, float3 sky) {
    float3 sun = normalize(SUN), pole = normalize(POLE), centre = normalize(PLANET) / APPARENT;
    float along = dot(d, centre), off2 = dot(centre, centre) - along * along;
    float3 colour = sky;
    float edge = sqrt(off2), soft = max(fwidth(edge), 1e-4);
    float3 e = normalize(cross(pole, float3(0, 0, 1))), f = cross(pole, e);
    // Glow of its air outside of the disc, brighter on the lit side.
    float3 rim = normalize(d * along - centre);
    float day = saturate(dot(rim, sun) * .9 + .25);
    colour += float3(.085, .42, 1.0) * day * (1.5 * exp(-max(edge - 1, 0) * 55) + .30 * exp(-max(edge - 1, 0) * 8)) * smoothstep(1 - soft, 1 + soft, edge);
    // The ball.
    float hit = along - sqrt(max(1 - off2, 0));
    float3 n = off2 < 1 ? d * hit - centre : rim;
    float2 uv = float2(atan2(dot(n, f), dot(n, e)) / TAU + .5, .5 - asin(clamp(dot(n, pole), -1, 1)) / (TAU * .5));
    float lod = log2(max(1536 * soft / (TAU * max(sqrt(max(1 - off2, 0)), .12)), 1)) + .2;
    float3 bands = albedo.SampleLevel(wrap, uv, lod).rgb;
    float sunward = dot(n, sun), light = smoothstep(-.20, .72, sunward) * (.35 + .65 * saturate(sunward + .1));
    // Shadow of the rings: the way from the ball to the sun through the plane of the rings.
    float up = dot(n, pole), rise = dot(sun, pole);
    float t = -up / rise;
    float shade = t > 0 ? ringBand(length(n + sun * t)) : 0;
    light *= 1 - .72 * shade;
    float facing = saturate(-dot(n, d));
    bands = lerp(lerp(float3(.045, .115, .24), bands, .45) * float3(.7, .9, 1.05), bands, saturate(light * 2.2));
    float3 ball = bands * float3(.62, 1.0, 1.10) * light * 4 + (.55 + .90 * smoothstep(0, .3, dot(bands, .33))) * float3(.0008, .0100, .0420) * (1 - .75 * light)
                + float3(.16, .58, 1.10) * pow(1 - facing, 4) * (.05 + 2.2 * saturate(sunward + .16));
    colour = lerp(ball, colour, smoothstep(1 - soft, 1 + soft, edge));
    // The rings, in front of the ball or behind it.
    float slope = dot(d, pole), far = dot(centre, pole) / slope;
    float3 q = d * far - centre;
    float r = length(q), wide = max(fwidth(r), 1e-4);
    float bandHere = (ringBand(r - wide * .4) + ringBand(r) + ringBand(r + wide * .4)) / 3;
    bool hidden = off2 < 1 && far > hit;
    if (far <= 0 || hidden) bandHere = 0;
    // The shadow of the ball lies on the far side of the rings.
    float back = dot(q, sun);
    float dark = back < 0 ? smoothstep(1.03, .97, length(q - sun * back)) : 0;
    float3 ring = float3(.42, .72, 1.05) * (.62 * (1 - .80 * dark)) + float3(.01, .02, .04);
    return lerp(colour, ring, bandHere * .72);
}

float3 skyLight(float3 d) {
    float up = max(d.y, 0);
    float3 c = lerp(float3(.0030, .0230, .0560), float3(.0010, .0050, .0180), smoothstep(0, .6, up));
    // Green light of the aurora in the thin air near the horizon, blue light below the planet.
    float left = saturate(.5 - .9 * d.x) * saturate(-d.z + .4);
    c += float3(.002, .034, .026) * exp(-up * 5) * (.30 + left);
    c += float3(.008, .022, .042) * exp(-up * 7) * pow(saturate(dot(d, normalize(PLANET))), 3) * 1.6;
    // The band of the galaxy with its dark lanes, from behind the aurora down to the planet. q runs along it and across.
    float3 across = float3(.711, .621, .328), e1 = normalize(cross(across, float3(0, 0, 1))), e2 = cross(across, e1);
    float2 q = float2(atan2(dot(d, e1), dot(d, e2)), dot(d, across));
    q.y += .05 * (value(q * 5 + 2) - .5);
    float cloud = value(q * 8) * .40 + value(q * 19 + 4) * .30 + value(q * 43 + 9) * .18 + value(q * 97) * .12;
    float lane = value(q * float2(9, 17) + 17) * .45 + value(q * float2(23, 41) + 3) * .33 + value(q * 88 + 5) * .22;
    float g = exp(-square1(q.y / .062)), dense = g * smoothstep(.22, .72, cloud) * (1 - .85 * smoothstep(.42, .66, lane) * exp(-square1(q.y / .040)));
    c += lerp(float3(.006, .040, .105), float3(.040, .088, .165), square1(dense)) * dense * 2.9;
    float3 dx = ddx(d), dy = ddy(d);
    float clear = smoothstep(.03, .34, up);
    float3 s = stars(d, dx, dy, 34, .06, .045, 1) + stars(d, dx, dy, 150, .28 + .6 * dense, .0080, 2) + stars(d, dx, dy, 420, .42 + .58 * dense, .0110 + .030 * dense, 3);
    return c + s * clear;
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float3 d = normalize(i.local);
    s.color = 0;
    s.emissive = throughAir(planetLight(d, skyLight(d)), i.parameters.xyz + d * 860, i.parameters.xyz, i.parameters.w);
    s.alpha = 1;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
