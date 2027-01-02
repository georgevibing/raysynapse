// The engine's terrain layer program, a host surface shader staged by
// raysynapse_stage_terrain_layers under the reserved name terrain_layers. It blends up to four
// textured layers by the terrain's RGBA8 weight map, sampled per pixel, so a painted path
// keeps its width and contrast at every chunk level. Pipeline::setTerrainLayers binds the
// layers: three texture arrays of four layers, the weight map and the layer factors, in
// group 2 on WebGPU and through the MAPS table (t10 to t14) on D3D12. See docs/terrain.md.
struct TerrainLayer {
    float4 base;    // Linear base colour factor. Alpha: Material::wetting.
    float4 factors; // Roughness, metallic, normal scale, repeats a metre (1 / tiling).
};
struct TerrainPlacement {
    float4 grid;   // World x and z of sample (0, 0), samples a metre, layer count.
    float4 extent; // Columns, rows, 1 / columns, 1 / rows of the weight map.
    TerrainLayer layers[4];
};
[[vk::binding(0,2)]] Texture2DArray<float4> terrainBase : register(t10);
[[vk::binding(1,2)]] Texture2DArray<float4> terrainNormal : register(t11);
[[vk::binding(2,2)]] Texture2DArray<float4> terrainOrm : register(t12);
[[vk::binding(3,2)]] Texture2D<float4> terrainWeights : register(t13);
[[vk::binding(4,2)]] StructuredBuffer<TerrainPlacement> terrainPlacement : register(t14);

void materialSurface(MaterialInput i, inout MaterialSurface s) {
#ifndef PAGE_CAST // Layers change no depth: shadow pages draw the ground as it is.
    TerrainPlacement t = terrainPlacement[0];
    // Derivatives first, while every pixel of the quad is still running.
    float2 dx = ddx(i.position.xz), dy = ddy(i.position.xz);
    // The weight map has a texel a sample; texel centres sit on the samples.
    float2 grid = clamp((i.position.xz - t.grid.xy) * t.grid.z, 0., t.extent.xy - 1);
    float4 w = terrainWeights.SampleLevel(wrap, (grid + .5) * t.extent.zw, 0);
    uint count = uint(t.grid.w);
    w *= float4(1, count > 1 ? 1 : 0, count > 2 ? 1 : 0, count > 3 ? 1 : 0);
    float total = w.x + w.y + w.z + w.w;
    w = total > 1e-4 ? w / total : float4(1, 0, 0, 0);
    // Tangent along +x in the surface and bitangent along +z, as the terrain's vertices.
    float3 n = i.normal;
    float3 tangent = normalize(float3(1, 0, 0) - n * n.x);
    float3 bitangent = -cross(n, tangent);
    float3 color = 0, m = 0;
    float rough = 0, metal = 0, ao = 0;
    float4 wetting = 0;
    [unroll] for (uint k = 0; k < 4; ++k) {
        if (w[k] <= 0)
            continue;
        TerrainLayer l = t.layers[k];
        float repeat = l.factors.w;
        // From the terrain's corner, as Vertex::uv with TerrainSettings::tiling: the stock
        // surface with the same maps and tiling draws the same ground.
        float3 uv = float3((i.position.xz - t.grid.xy) * repeat, k);
        float2 gx = dx * repeat, gy = dy * repeat;
        float4 base = terrainBase.SampleGrad(wrap, uv, gx, gy);
        float3 bump = terrainNormal.SampleGrad(wrap, uv, gx, gy).xyz * 2 - 1;
        float4 maps = terrainOrm.SampleGrad(wrap, uv, gx, gy);
        float r = saturate(l.factors.x * maps.g);
        // Effects::filterNormals: soften near-Nyquist normal detail as the stock surface does.
        [branch] if (frame.reserved[1].z > 0 && l.factors.z > 0) {
            uint width, height, layers;
            terrainNormal.GetDimensions(width, height, layers);
            float2 pixels = float2(width, height);
            float footprint = max(dot(gx * pixels, gx * pixels), dot(gy * pixels, gy * pixels));
            [branch] if (footprint < 6.25) {
                float3 mean = 0;
                [unroll] for (int j = 0; j < 4; ++j) {
                    float2 at = uv.xy + ((j & 1) != 0 ? .25 : -.25) * gx + ((j & 2) != 0 ? .25 : -.25) * gy;
                    mean += unit(terrainNormal.SampleLevel(wrap, float3(at, k), 0).xyz * 2 - 1);
                }
                mean *= .25;
                float blend = 1 - smoothstep(1.45, 6.25, footprint);
                bump = lerp(bump, mean, blend);
                float variation = blend * saturate(1 - dot(mean, mean)) * square(l.factors.z);
                if (variation > 1e-6)
                    r = sqrt(sqrt(saturate(square(square(r)) + min(.04, .5 * variation))));
            }
        }
        color += w[k] * base.rgb * l.base.rgb;
        m += w[k] * float3(bump.xy * l.factors.z, bump.z);
        rough += w[k] * r;
        metal += w[k] * saturate(l.factors.y * maps.b);
        ao += w[k] * maps.r;
        wetting += w[k] * wettingShares(uint(l.base.a));
    }
    s.color = color;
    s.alpha = 1;
    s.normal = normalize(n * m.z + tangent * m.x + bitangent * m.y);
    s.roughness = rough;
    s.metallic = metal;
    s.occlusion = ao;
    s.emissive = 0;
    s.wetting = wetting;
#endif
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
