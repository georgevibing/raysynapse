// SPDX-License-Identifier: MIT
// Cables that hang from the gate and swing in the wind, single grains of sand in the air, stones and pebbles.
// ../flight.hpp says what the corners of a grain and of a stone hold.
//
// parameters: x, y, z = camera, w = seconds in the loop. Cables do not read them.
// Vertex of a cable: position = where the cable hangs, normal = outwards from its middle,
//         uv = (share of the length, unused), colour = seed, length / 8, thickness / .2, swings in a loop / 16.
#include "light.slang"
#include "beat.slang"
#include "flight.slang"

float groundAt(float first, float4 rest, float k) {
    float x = saturate(k) * 4;
    float4 from = float4(first, rest.xyz);
    int i = min(int(x), 3);
    return lerp(from[i], rest[i], x - i);
}
// Where a grain is at time t, and in w its share of the full size. 0 while it lies on the ground.
float4 grainAt(MaterialVertexInput i, float t) {
    float2 from = i.position.xz, to = i.normal.xy;
    float high = i.normal.z, one = i.color.r, two = i.color.g;
    int kind = int(i.color.a + .5);
    if (kind == 2) {
        // It hops over the ground, faster and faster, rises over the lip and spirals to the hole.
        float over = length(to - from) * 1.06, all = over + 26, life = 2.1 + over * .055 * (.7 + .6 * two);
        float held = min(t, 13.05), turn = (held - 4.6) / life + one, u = frac(turn), born = held - u * life;
        float s = all * pow(max(u, 1e-4), 1.7), k = s / over, m = (s - over) / 26, fall = max(t - 13.05, 0);
        float size = born > lerp(5.4, 8.4, hash(float2(floor(turn), one * 91))) ? 1 : 0;
        float low = groundAt(i.position.y, i.tangent, k);
        float3 p;
        if (k < 1) {
            p.xz = groundWay(from, to, k);
            p.y = low + .04 + high * smoothstep(.05, 1, k) + .45 * two * abs(sin(k * PI * (3 + 4 * one))) * (1 - k);
        } else {
            p = spiralWay(float2(to.x, low + .04 + high), holeSeen(i.parameters.xyz), 2.4 + 2.8 * two, 3.7 + 3.4 * one, m) + float3(0, 0, (to.y - 2.4) * (1 - m));
            size *= 1 - smoothstep(.72, 1, m);
        }
        p += float3(0, -4.6 * fall, 1.6 * one) * fall;
        return float4(p, p.y > low - .1 || k > 1.02 ? size * step(fall, 1.6) : 0);
    }
    if (kind == 4) {
        float w = (t - 8.12 - .3 * one) / (1.1 + 1.3 * two), k = 1 - square(1 - saturate(w));
        float2 at = lerp(from, to, k);
        return float4(at.x, groundAt(i.position.y, i.tangent, k) + high * 4 * w * (1 - w), at.y, w > 0 && w < 1 ? 1 : 0);
    }
    float far = length(from), start = lerp(8.15, 10.0, one * one) + .012 * far, end = 13.05 + .4 * two;
    float up = min(t, end) - start;
    if (up < 0) {
        // While the ring charges single grains jump up and fall back.
        float push = smoothstep(2.6, 8, t) * exp(-far / 26), step_ = .45 + .4 * two, turn = t / step_ + one * 9, f = frac(turn) * step_;
        float throw_ = 2.1 * push * hash(float2(floor(turn), two * 77)), h = throw_ * f - 4.9 * f * f;
        return float4(from.x, i.position.y + h, from.y, kind == 3 && h > .01 && t > 2.6 ? 1 : 0);
    }
    float k = 1 - exp(-.15 * up), fall = max(t - end, 0);
    float2 at = lerp(from, to, k) + .22 * float2(sin(up * .9 + one * 50), cos(up * 1.1 + two * 50)) * saturate(up);
    float low = groundAt(i.position.y, i.tangent, k), h = high * (1 - exp(-1.3 * up)) * (1 + .13 * sin(up * 1.7 + one * 40)) - 3.4 * fall * fall;
    return float4(at.x, low + h, at.y, h > 0 ? 1 : 0);
}

void grainVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float t = i.time;
    float3 eye = i.parameters.xyz;
    int kind = int(i.color.a + .5);
    float size = i.color.b;
    if (kind >= 5) {
        // A stone comes out of the ground when the way opens, hangs and turns, falls and is covered again.
        float one = i.color.r, two = i.color.g, start = 8.15 + 1.1 * one, end = 13.05 + .3 * two, up = max(min(t, end) - start, 0), fall = max(t - end, 0);
        float3 p = i.position, corner = i.normal * size;
        if (kind == 5) {
            float turn = up * (.5 + 1.6 * two), h = i.uv.x * (1 - exp(-.9 * up)) * (1 + .1 * sin(up * 1.3 + one * 30)) - 4.4 * fall * fall;
            corner = float3(corner.x * cos(turn) - corner.y * sin(turn), corner.x * sin(turn) + corner.y * cos(turn), corner.z);
            corner = float3(corner.x, corner.y * cos(turn * .7) - corner.z * sin(turn * .7), corner.y * sin(turn * .7) + corner.z * cos(turn * .7));
            p.xz -= normalize(p.xz) * i.uv.y * up * .55;
            p.y += max(h, size * .2) - size * 2.2 * (1 - smoothstep(start - .25, start + .1, t) * (1 - smoothstep(15, 17, t)));
        } else
            p.y += size * .25;
        v.position = p + corner;
        v.normal = normalize(corner);
        return;
    }
    float4 now = grainAt(i, t);
    float3 way = now.xyz - grainAt(i, t - .006).xyz, to = eye - now.xyz;
    // Most are as thin as a pixel can show. One that passes close to the camera is left out.
    float2 limits = length(to) * (frac(i.color.a) > .1 ? float2(.0005, .0011) : float2(.0010, .0020));
    float wide = clamp(size, limits.x, limits.y) * now.w * smoothstep(7, 14, length(to));
    float long_ = length(way) < .25 ? length(way) : 0; // A long step means that the particle restarted.
    float3 along = long_ > .004 ? way / max(length(way), 1e-4) : float3(0, 1, 0), side = normalize(cross(along, to));
    // A thin rhombus: its ends run out to points.
    v.position = now.xyz + side * (i.uv.x - i.uv.y) * .75 * wide + along * (i.uv.x + i.uv.y - 1) * (.75 * wide + .7 * long_ * step(.01, now.w));
    v.normal = normalize(to);
}

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    if (i.color.a > 1.5) return grainVertex(i, v);
    float seed = i.color.r, wide = i.color.b * .2, down = i.uv.x * i.color.g * 8;
    float swings = floor(i.color.a * 16 + .5), turn = 2 * PI * (i.time * swings / LOOP + seed);
    // A slow push and a small second swing, both a whole number of times in the loop.
    float bend = i.uv.x * i.uv.x;
    float2 way = float2(cos(seed * 40), .6 * sin(seed * 40));
    float2 shift = way * (.13 * sin(turn) + .05 * sin(2 * turn + 1 + 2.5 * i.uv.x)) + float2(.02, .05);
    shift *= bend * i.color.g * 8;
    v.position = i.position + float3(shift.x, -down + .5 * dot(shift, shift) / max(i.color.g * 8, .1), shift.y) + i.normal * wide;
    v.normal = i.normal;
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    // The hook at the end is worn steel, the cable is black.
    float hook = step(1.001, i.uv.x);
    s.color = lerp(float3(.035, .030, .027), float3(.30, .19, .09), hook);
    s.alpha = 1;
    s.metallic = .7 * hook;
    s.roughness = lerp(.6, .45, hook);
    s.occlusion = .8;
    s.emissive = 0;
    if (i.color.a > 1.5) {
        bool stone = i.color.a > 4.5;
        s.color = stone ? float3(.16, .052, .022) * (.7 + .8 * i.color.r) : float3(.55, .17, .045) * (.7 + .9 * i.color.g);
        s.metallic = 0;
        s.roughness = .95;
        s.occlusion = 1;
        // Most grains are blended and soft at their ends. Those that shine are solid and ignore this.
        if (!stone) s.alpha = saturate(1.9 * (1 - abs(i.uv.x + i.uv.y - 1) - abs(i.uv.x - i.uv.y)));
    }
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    if (i.color.a < 1.5) return lit;
    float t = i.parameters.w, dark = darkAt(t);
    lit = nightEye(lit, float3(.55, 1.0, 1.9), .9 * dark);
    float share = .05 * saturate(dot(s.normal, normalize(float3(0, 9, 0) - i.position)) + .3);
    if (i.color.a < 4.5) {
        // Each grain takes another share of the light of the ring, most of them little. A blended one gets
        // more, because it fades in motion. In the opening the gas is behind them and shines through.
        float chance = frac(i.color.g * 7.3);
        share = frac(i.color.a) > .1 ? .25 + .60 * chance : .30 + 1.20 * chance * chance * chance;
        share = max(share, .30 * smoothstep(4, 2, i.position.z) * smoothstep(.5, 2.5, i.position.y));
        // By day light goes through and round a grain, as if it always faced the sun.
        lit = s.color * float3(1.25, .70, .36) * (1 - dark);
    }
    return lit + airGlow(i.position, i.parameters.xyz, t) * share * dark;
}
