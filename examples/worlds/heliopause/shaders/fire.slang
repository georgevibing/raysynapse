// SPDX-License-Identifier: MIT
// Sparks from the bearings of the drive and small arcs between its hubs: kinds 6 and 7 of dust.slang.
// They live in the space of the drive.
//
// Sparks: position = where they start, normal = direction of the spray, uv = corner,
//         colour = 6 / 8, two seeds, lives in a loop / 64.
// Arcs:   position = point on the straight line, normal = that line, its length in metres,
//         uv = (place along it, side), colour = 7 / 8, seed, 0, 0.

float strikeAt(float t, float seed) {
    float step = floor(t * 12), pick = hash(float2(step, seed * 91));
    return smoothstep(5.8, 7.2, t) * (1 - smoothstep(12.7, 13.3, t)) * (pick > .60 ? 1 : 0);
}
float sprayAt(float t, float seed) {
    float burst = frac(t * 5 / LOOP + seed);
    return smoothstep(3.4, 5.0, t) * (1 - smoothstep(13.2, 14.4, t)) * smoothstep(.55, .50, burst);
}

void fireVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float t = i.time;
    float3 eye = i.parameters.xyz;
    if (i.color.r > .8) {
        float s = i.uv.x, wide = length(i.normal);
        float3 way = i.normal / max(wide, 1e-4);
        float3 a = normalize(cross(way, float3(0, 0, 1) + way.yzx * .01)), b = cross(way, a);
        float key = floor(t * 24) + i.color.g * 57;
        float envelope = sin(PI * saturate(s));
        float2 jag = 0;
        float cells = 5, size = .30;
        for (int k = 0; k < 3; ++k) {
            float x = s * cells, f = x - floor(x);
            float2 p = float2(hash(float2(floor(x), key + k * 13)), hash(float2(floor(x) + 31, key + k * 13)));
            float2 q = float2(hash(float2(floor(x) + 1, key + k * 13)), hash(float2(floor(x) + 32, key + k * 13)));
            jag += (lerp(p, q, f) - .5) * size;
            cells *= 2.3; size *= .5;
        }
        float3 p = i.position + (a * jag.x + b * jag.y) * envelope * wide;
        float3 side = normalize(cross(way, eye - p));
        v.position = p + side * (i.uv.y - .5) * .13 * strikeAt(t, i.color.g);
    } else {
        float lives = max(1, floor(i.color.a * 64 + .5));
        float turn = t * lives / LOOP + i.color.g;
        float age = frac(turn) * 1.1;
        float key = floor(turn) + i.color.b * 113;
        float3 spread = float3(hash(float2(key, 1.7)), hash(float2(key, 5.1)), hash(float2(key, 9.3))) - .5;
        float3 speed = i.normal * (2.2 + 3.4 * hash(float2(key, 3.3))) + spread * 4.2;
        float drag = (1 - exp(-1.6 * age)) / 1.6;
        float3 p = i.position + speed * drag + float3(0, -4.4 * age * age * .5, 0);
        float3 way = speed * exp(-1.6 * age) + float3(0, -4.4 * age, 0);
        float3 side = normalize(cross(way, eye - p));
        float on = sprayAt(t, i.color.b * .37) * (1 - age / 1.1);
        v.position = p + way * (i.uv.x - .5) * .034 + side * (i.uv.y - .5) * .026 * step(.01, on);
    }
    v.normal = normalize(eye - v.position);
}
float fireAlpha(float2 uv, float4 color, float t) {
    float across = 1 - abs(uv.y * 2 - 1);
    if (color.r > .8) return saturate(pow(across, 6) + pow(across, 1.6) * .22) * strikeAt(t, color.g);
    return pow(across, 1.4) * smoothstep(0, .3, uv.x) * sprayAt(t, color.b * .37);
}
float3 fireColor(float2 uv, float4 color) {
    if (color.r > .8) return lerp(float3(1.2, 2.2, 7), float3(16, 20, 30), pow(1 - abs(uv.y * 2 - 1), 8));
    return float3(40, 15, 3.2);
}
