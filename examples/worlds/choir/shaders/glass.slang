// SPDX-License-Identifier: MIT
// Leaded glass with daylight behind it.

void glassSurface(MaterialInput i, float4 map, inout MaterialSurface s) {
    float3 paint = map.rgb;
    float3 p = i.position;
    // Old panes let through uneven light, less behind ivy and dirt.
    float cloud = noise(p * .8) * .6 + noise(p * 2.7) * .4;
    float dirt = lerp(.60, 1.25, cloud);
    float high = lerp(.75, 1.15, saturate(p.y / 11));
    // Thick old glass: deep colours, and pale panes that glow less than the sky.
    paint = paint * lerp(.62, 1.05, saturate(dot(paint, float3(.3, .5, .2)) * 2.2));
    paint = max(paint, dot(paint, float3(.2, .5, .3)) * .12);
    float3 glow = paint * dirt * high * 2.1;
    s.emissive = glow * (.35 + .65 * i.parameters.z);
    s.color = paint * .15 + .004;
    s.roughness = .28;
    s.metallic = 0;
}
