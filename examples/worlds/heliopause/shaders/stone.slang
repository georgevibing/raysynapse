// SPDX-License-Identifier: MIT
// Concrete of the foundations and the rocks of the desert.
//
// parameters: x, y, z = camera, w = darkness of the eclipse.
// Maps: albedo, normal, orm = cavities (red), roughness (green), height (blue).
// Vertex colour: red = open sky, green = worn edge, blue = tone, alpha = 0 concrete, 1 / 8 dark rock,
// 2 / 8 red sandstone, 3 / 8 the walls of the mesas.
#include "light.slang"

// Thin cracks along the borders between random cells. z of the result says how wide one is here.
float crackAt(float2 p) {
    p += (float2(noise(p * 2.3), noise(p * 2.3 + 19)) - .5) * .55;
    float2 cell = floor(p);
    float first = 9, second = 9;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float2 c = cell + float2(x, y), at = c + float2(hash(c), hash(c + 71.3));
            float d = length(at - p);
            if (d < first) { second = first; first = d; }
            else second = min(second, d);
        }
    return second - first;
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float4 look = i.color;
    float3 picture = albedo.Sample(wrap, i.uv).rgb, data = orm.Sample(wrap, i.uv).rgb;
    float wide = orm.Sample(wrap, i.uv * .13 + look.b).b;
    float tone = dot(picture, float3(.3, .5, .2));
    // Sand has blown against it for a long time: red near the ground and on every ledge.
    float3 color = lerp(picture, tone * float3(1.25, .92, .70), .6) * lerp(.62, .95, look.b) * .80;
    float streak = orm.Sample(wrap, float2(i.uv.x * .9, i.uv.y * .06) + look.b).b;
    color *= lerp(1, .52, smoothstep(.45, .75, streak) * (1 - saturate(i.normal.y)));
    float2 change = fwidth(i.uv) * .55;
    // Beds of the mesas go through all their walls at the same height.
    float beds = .55 * noise(float2(i.position.y * .55 + wide * 1.2, 3)) + .45 * noise(float2(i.position.y * 1.7 + wide, 9));
    if (look.a > .4)
        color = tone * lerp(float3(1.15, .47, .29), float3(2.25, .98, .55), smoothstep(.3, .7, beds)) * lerp(.85, 1.1, wide);
    else if (look.a > .25)
        color = tone * lerp(float3(2.7, .86, .40), float3(3.1, 1.25, .62), wide) * lerp(.75, 1.05, look.b);
    else if (look.a > .1)
        color = tone * float3(.78, .56, .45) * lerp(.7, 1.1, look.b);
    if (look.a < .1) {
        // Only here and there, wider where the wall is damaged.
        float2 wall = i.uv * .55 + look.b * 40;
        float here = smoothstep(.50, .72, noise(wall * .45 + 7) + look.g * .25);
        float gap = crackAt(wall), blur = max(change.x, change.y);
        float crack = smoothstep(.030 * here + blur, .004, gap) * here * saturate(1.6 - blur * 9);
        color *= 1 - .78 * crack;
        // Rust that rain once washed out of the steel inside.
        float rust = smoothstep(.62, .80, noise(float2(i.uv.x * 1.1 + 3, i.uv.y * .10) + look.b * 9)) * (1 - saturate(i.normal.y));
        color = lerp(color, color * float3(1.05, .48, .22), rust * .75);
    }
    float low = saturate(1 - (i.position.y + .5) / 4.2);
    float dust = saturate(smoothstep(.55, .95, i.normal.y + (data.b - .5) * .5) + low * low * (.5 + wide) * (look.a < .1 ? 1 : look.a < .4 ? .55 : .2));
    color = lerp(color, float3(.42, .140, .052), dust * .88);
    color = lerp(color, color * 1.35 + .02, look.g * .5);
    s.color = color;
    s.alpha = 1;
    s.metallic = 0;
    s.roughness = lerp(.9, .97, dust);
    s.occlusion = look.r * lerp(.55, 1, data.r);
    s.emissive = 0;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { 
    lit = nightEye(lit, float3(.42, 1.0, 2.4), .93 * i.parameters.w);
    return aerial(lit * lerp(.6, 1, i.color.r), i.position, i.parameters.xyz, view, i.parameters.w);
}
