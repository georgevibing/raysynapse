// SPDX-License-Identifier: MIT
// Everything solid in the choir. The browser compiles each surface shader several times before the first
// picture, so stone, glass and brass share one. parameters.w: 0 to 6 stone, 10 to 14 brass, 20 glass.
#include "common.slang"
#include "stone.slang"
#include "gold.slang"
#include "glass.slang"

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float4 map = albedo.Sample(wrap, i.uv); // Implicit derivatives have to be in uniform control flow in WGSL, so this comes before any branch.
    if (i.parameters.w < 9) stoneSurface(i, map, s);
    else if (i.parameters.w < 19) goldSurface(i, map, s);
    else glassSurface(i, map, s);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float kind = i.parameters.w;
    if (kind > 19) return lit;
    if (kind > 12.5 && kind < 13.5) {
        float facing = saturate(dot(view, s.normal)), charge = i.parameters.y;
        lit += float3(.08, .22, .55) * pow(1 - facing, 3.5) * (.35 + 1.1 * charge); // Air at the edge of the planet.
        // The lamp at the centre lights up and shines through sea and cloud.
        float thin = .2 + 2.4 * dot(s.color, .33);
        lit += float3(1.0, .64, .22) * charge * 20 * pow(facing, 60); // The flame itself.
        lit += float3(1.0, .50, .11) * charge * thin * (21 * pow(facing, 34) + 3 * pow(facing, 6));
    }
    if (kind > 9 && kind < 11.5) {
        // Brass mirrors the glowing planet. Rough places smear it.
        float3 to = float3(0, 5.8, 12) - i.position, back = reflect(-view, s.normal);
        float along = dot(to, back), wide = 1.2 + .7 * s.roughness * length(to), miss = dot(to, to) - along * along;
        float glow = exp(-miss / (wide * wide)) * 14 / (wide * wide) + 26 * exp(-miss * 2.2) * smoothstep(.55, .25, s.roughness);
        lit = lerp(lit, lit * lit * 1.6 / (lit + .25), .6 * i.parameters.y) + s.color * float3(1, .72, .36) * glow * i.parameters.y * s.occlusion * step(0, along);
    }
    return i.position.y < 0 ? drowned(lit, i.position, view, i.parameters.z, i.parameters.x) : lit;
}
