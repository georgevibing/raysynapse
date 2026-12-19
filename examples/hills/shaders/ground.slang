// SPDX-License-Identifier: MIT
// The Hills ground: four layers blended by the terrain's weight map. The terrain writes the map
// into the vertex colour (engine/render/terrain.hpp, Heights::weights): red grass, green rock,
// blue the path and alpha dry earth. This file is the game's, not the renderer's.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float4 w = i.color;
    w /= max(w.r + w.g + w.b + w.a, 1e-4);
    // A soft variation of a few metres, so large layers are not flat colour.
    float2 p = i.position.xz;
    float vary = .5 + .25 * sin(p.x * .37 + sin(p.y * .21) * 2) + .25 * sin(p.y * .29 + sin(p.x * .17) * 2);
    float3 grass = lerp(float3(.10, .20, .05), float3(.20, .30, .08), vary);
    float3 rock = lerp(float3(.26, .25, .23), float3(.38, .36, .33), vary);
    float3 path = lerp(float3(.36, .28, .18), float3(.46, .37, .25), vary);
    float3 earth = lerp(float3(.30, .24, .14), float3(.40, .33, .20), vary);
    s.color = grass * w.r + rock * w.g + path * w.b + earth * w.a;
    s.roughness = dot(w, float4(.92, .75, .97, .95));
    s.metallic = 0;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
