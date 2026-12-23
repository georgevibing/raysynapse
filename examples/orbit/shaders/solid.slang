// SPDX-License-Identifier: MIT
// The surface of every solid thing in Tidal Relay. Above the water it is the stock material.
// Below, the water takes the red out with depth and sunlight arrives in moving caustics.
//
// parameters: x = seconds, y = caustic strength, zero for maps without the pattern in blue,
//             z = sway of leaves or sag of the tow line, w = darkening of rock that the swell wets.
// Vertex colour: rgb tints the map, alpha holds baked ambient occlusion.
#include "sea.slang"

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float open = saturate(i.color.a);
    s.alpha = saturate(s.alpha / max(open, .01));
    s.occlusion *= open;
    s.color *= lerp(.42, 1, open);
    float3 p = i.position;
    // Sampled without a condition, which WebGPU requires.
    float glint = caustics(p.xz + p.y * float2(.35, .25), i.parameters.x) * i.parameters.y;
    float lap = .045 * sin(i.parameters.x * 1.3 + p.x * 1.7) + .035 * sin(i.parameters.x * .9 + p.z * 2.3);
    float wet = i.parameters.w * smoothstep(.38 + lap, .08 + lap, p.y);
    s.color *= 1 - .62 * wet;
    s.roughness = lerp(s.roughness, .32, wet * step(0, p.y));
    float depth = max(0, lap * .5 - p.y);
    float sink = saturate(depth * 14);
    float path = depth * 2.3;
    s.color *= lerp(1, exp(-ABSORB * path) * (.72 + 2.6 * glint * exp(-.25 * depth)), sink);
    s.emissive = lerp(s.emissive, s.emissive * exp(-ABSORB * path) + GLOW * (1 - exp(-.42 * path)), sink);
    s.roughness = lerp(s.roughness, 1, sink);
    s.metallic *= 1 - sink;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
