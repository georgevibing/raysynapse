// SPDX-License-Identifier: MIT
// The surface of the lagoon: ripples, sky, sun glints and foam over whatever lies below.
//
// parameters: x = seconds, y = foam strength, z = glint strength.
// Maps: albedo = distance to the shore (red, 1.6 units) and depth (green, 3 units), normal = ripples,
//       orm = foam pattern (red, evenly spread), slow noise (green), caustics (blue).
// Vertex colour: red = foam from wakes and splashes, green = churned water under it.
#include "sea.slang"

static const float2 EXTENT = float2(48, 36); // Same as Shore::extent in reef.hpp.
static const float3 SUN = float3(-.5139, .7977, -.3154); // Same as the light in tidal.hpp.

float3 ripple(float2 p, float time) {
    float2 a = normalMap.Sample(wrap, p * .115 + float2(.021, .013) * time).xy * 2 - 1;
    float2 b = normalMap.Sample(wrap, p.yx * .19 + float2(-.017, .026) * time).xy * 2 - 1;
    float2 swell = float2(cos(p.x * .55 + p.y * .32 + time * .9), cos(p.y * .62 - p.x * .21 + time * .74)) * .035;
    return float3(a + b * .8, 0) * .55 + float3(swell, 0);
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float2 p = i.position.xz;
    float t = i.parameters.x;
    // Past the map lies open sea, which gets deep before the sea floor ends.
    float4 land = albedo.Sample(wrap, clamp(p / EXTENT + .5, .001, .999));
    float open = smoothstep(0, 5, max(abs(p.x) - 23.5, abs(p.y) - 17.5));
    land.rg = lerp(land.rg, 1, open);
    float3 r = ripple(p, t);
    float3 n = i.normal;
    s.normal = normalize(float3(n.x + r.x, n.y, n.z + r.y));
    float slow = orm.Sample(wrap, p * .045 + float2(.004, -.003) * t).g;
    float wide = orm.Sample(wrap, p * .017 + float2(-.0015, .001) * t).g;
    float lace = orm.Sample(wrap, p * .13 + r.xy * .05 + float2(.006, .010) * t).r;
    float fine = orm.Sample(wrap, p * .31 - r.xy * .04 + float2(-.012, .007) * t).r;
    float pattern = smoothstep(.16, .84, lace * .55 + fine * .45); // Spread evenly again after the mix

    // The swell runs up the rock and back. A second, broken line drifts away from it.
    float d = land.r * 1.6;
    float reach = .05 + .16 * slow + .035 * sin(t * 1.15 + slow * 19);
    float shore = 1 - smoothstep(reach * .3, reach * 1.9, d);
    float drift = frac(t * .11 + slow * 2.3);
    float line = exp(-square1((d - .18 - drift * .7) / .06)) * (1 - drift) * smoothstep(.0, .2, drift) * .42;
    float wake = saturate(i.color.r);
    float cover = saturate(max(max(shore * .68, line), wake));
    // Thin foam is a veil with holes, thick foam closes. The edge fades instead of ending.
    float thick = saturate((pattern - 1 + cover * 1.1) / .6) * smoothstep(.06, .40, cover);
    float holes = smoothstep(.16, .60, orm.Sample(wrap, p * .73 + r.xy * .06 + float2(.010, -.014) * t).r);
    float foam = saturate((1 - exp(-2.3 * thick)) * lerp(.22 + .70 * holes, .96, thick * thick)) * i.parameters.y;

    // Depth decides how much of the sea floor is left. The water in front of it has a colour of
    // its own, takes the sun and the shadows on its surface, and carries the caustic lines.
    float depth = land.g * DEEPEST, clear = exp(-.50 * depth);
    float churn = saturate(i.color.g);
    float net = caustics(p + r.xy * .30, t);
    float light = pow(net, 1.5) * (.35 + .65 * smoothstep(.2, .7, wide * .6 + slow * .4)) * smoothstep(.2, .9, depth);
    float3 tint = lerp(float3(.002, .060, .068), float3(.004, .135, .128), clear) * (.95 + .40 * wide);
    tint += light * float3(.10, .52, .44) * (.5 + .8 * clear);
    tint = lerp(tint, float3(.10, .40, .38), churn * .5);
    s.color = lerp(tint, float3(.90, .95, .94), foam);
    s.alpha = lerp(clamp(1 - clear * .92 + .25 * light, .30, .76), .95, foam);
    s.alpha = lerp(s.alpha, 1, open);
    s.roughness = 1; // materialColor adds the sun and the sky
    s.metallic = 0;
    s.occlusion = 1;
    s.emissive = 0;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float foam = saturate((s.alpha - .76) / .19) * step(max(abs(i.position.x) - 23.5, abs(i.position.z) - 17.5), 0);
    // The sun lies on the water in a few soft patches, where a breath of wind roughens it.
    float2 p = i.position.xz;
    float t = i.parameters.x;
    float gust = sin(p.x * .27 + t * .05) + sin(p.y * .41 - p.x * .17 - t * .04) + .5 * sin((p.x + p.y) * .71 + t * .07);
    float3 h = normalize(view + SUN);
    float spark = smoothstep(.90, 1., dot(s.normal, h)) * smoothstep(1.1, 2.3, gust) * i.parameters.z * .09;
    float facing = saturate(dot(s.normal, view));
    float sky = .02 + .98 * pow(1 - facing, 5);
    float3 add = float3(1, .95, .84) * spark * .9 + float3(.55, .78, .95) * sky * .5;
    return lit + add * (1 - foam) / max(s.alpha, .05);
}
