// SPDX-License-Identifier: MIT
// A ring on the water. The shock wave of a mine, a splash, or the edge of the relay's harbour.
//
// parameters: x = seconds, y = width of the band relative to the radius, z = crest height
//             in mesh units, w = foam from 0 for a clean band of light to 1 for a breaker.
// The mesh is a flat band of radius 1 with uv.y from 0 inside to 1 outside.
#include "sea.slang"

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float2 way = normalize(i.position.xz);
    float r = 1 + (i.uv.y - .5) * i.parameters.y;
    float lift = sin(3.14159 * saturate(i.uv.y * 1.25)) * i.parameters.z;
    v.position = float3(way.x * r, i.position.y + lift, way.y * r);
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float2 p = i.position.xz;
    float t = i.parameters.x, v = i.uv.y;
    float lace = orm.Sample(wrap, p * .23 + float2(.02, .03) * t).r * .6 + orm.Sample(wrap, p * .51).r * .4;
    float body = smoothstep(0, .55, v) * smoothstep(1, .86, v);
    float crest = exp(-square1((v - .80) / .085));
    float trail = saturate(smoothstep(.05, .75, v) * .8 - .1) * smoothstep(1, .84, v);
    float breaker = saturate(crest * .75 + smoothstep(1 - trail, 1.25 - trail * .8, lace));
    // The harbour: lantern light that lies on the water and shimmers with its caustics.
    float side = v - .5, net = caustics(p, t);
    float light = exp(-square1(side / .10)) * (.10 + 1.25 * net * net) + .55 * exp(-square1((side + .03 * (net - .5)) / .022)) * (.25 + .75 * lace);
    float w = i.parameters.w;
    float4 tint = float4(s.color, s.alpha);
    s.alpha = lerp(saturate(light * .10 * tint.a), tint.a * saturate(body * .34 + breaker * .8), w);
    s.color = lerp(tint.rgb, lerp(tint.rgb, float3(.95, .93, 1), saturate(breaker - crest * .55)), w);
    // Light adds to the water, so it is divided by the little cover it gets.
    s.emissive *= lerp(light * tint.a / max(s.alpha, .004), .25 * body + crest, w);
    s.roughness = .6;
    s.normal = float3(0, 1, 0);
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
