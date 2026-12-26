// A host surface shader that changes nothing, for kit-check --kept. Its material keeps its lobes, so it must draw
// what the stock surface draws. kept.hpp has the scene.
// parameters: xyz = scale of the base colour, w = 1 paints bands and bumps, to look at.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.color *= i.parameters.xyz;
    if (i.parameters.w == 1) {
        float band = smoothstep(-.1, .1, sin(i.local.y * 24));
        s.color *= lerp(float3(1, .55, .2), 1, band);
        s.roughness = lerp(.5, s.roughness, band);
        s.normal = normalize(s.normal + .12 * sin(i.local.zxy * 40));
    }
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
