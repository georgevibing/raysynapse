// Interface between a host surface shader and the stock passes. raysynapse_stage_material
// generates host-material.slang, which includes the host's file. That file defines
//   void materialSurface(MaterialInput i, inout MaterialSurface s);
//   float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit);
// The same surface function runs in the camera, sun map and shadow page passes, so a
// discard or a lowered alpha cuts the shadow as well. Both run for every covered pixel.
struct MaterialInput {
    float3 position;   // World space, metres.
    float3 local;      // Mesh space of this draw. Patterns stay attached when it moves.
    float3 normal;     // Interpolated world normal on the visible side, before the normal map.
    float2 uv;
    float4 color;      // Vertex colour.
    float4 parameters; // DrawStyle::parameters. Pass time here. Cached shadows follow changes.
};
// MaterialSurface::wetting, one for each value of render::Wetting.
static const float4 WETTING_AUTOMATIC=float4(1,0,0,0);
static const float4 WETTING_SEALED=float4(0,1,0,0);
static const float4 WETTING_POROUS=float4(0,0,1,0);
static const float4 WETTING_FOLIAGE=float4(0,0,0,1);
struct MaterialSurface {
    float3 color;    // Linear base colour, after texture, vertex and material factors.
    float alpha;     // Discarded below the material cutoff. Coverage for blended materials.
    float3 normal;   // World space. Normalized again after the host returns.
    float roughness; // [0, 1]
    float metallic;  // [0, 1]
    float occlusion; // [0, 1]. Scales indirect light only.
    float3 emissive; // Linear radiance.
    float3 baked;    // Scales the bounce of Scene::baked and DrawStyle::baked. Starts at 1. Dim it with the lamps.
    float4 wetting;  // How it takes water: one of the constants above or a mix by weight. Starts at Material::wetting.
    float height;    // Height within the material, [0, 1]. Water and thin snow fill the low parts first. Starts at .5.
};
// Quality::hostPictures, painted with Pipeline::paint. Read them in materialSurface or materialColor,
// for example hostPicture0.Sample(wrap, uv). wrap repeats a picture past its edges. A .r8 picture has red alone.
[[vk::binding(5,2)]] Texture2D<float4> hostPicture0 : register(t0,space4);
[[vk::binding(6,2)]] Texture2D<float4> hostPicture1 : register(t1,space4);
#include "behind.slang"
#include "material-vertex.slang"
#include <host-material.slang>

#ifdef LOBES
// The parameters of the shader use the words that hold the lobes of a stock material. The lobes of such a material are
// in the light words, seven of them from the place that the first lane names. See detail::appendLobes.
static float4 hostParameters;
void hostLobes(inout Instance a) {
    hostParameters=a.normal.w;
    uint at=uint(a.normal.x.w);
    a.normal.w=float4(asfloat(lightSet[at]),asfloat(lightSet[at+1u]),asfloat(lightSet[at+2u]),asfloat(lightSet[at+3u]));
    a.normal.x.w=asfloat(lightSet[at+4u]);
    a.normal.y.w=asfloat(lightSet[at+5u]);
    a.normal.z.w=asfloat(lightSet[at+6u]);
}
#endif
MaterialInput hostInput(Instance a,float3 position,float3 normal,float2 uv,float4 color,bool front) {
    MaterialInput i;
    i.position=position;
    // Columns of the inverse transpose are the rows of the inverse.
    float3 d=position-a.world.w.xyz;
    i.local=float3(dot(a.normal.x.xyz,d),dot(a.normal.y.xyz,d),dot(a.normal.z.xyz,d));
    i.normal=unit(normal)*(front?1:-1);
    i.uv=uv;
    i.color=color;
#ifdef LOBES
    i.parameters=hostParameters;
#else
    i.parameters=a.normal.w;
#endif
    return i;
}
MaterialSurface hostView(Surface s,Instance a) {
    MaterialSurface m;
    m.color=s.base.rgb; m.alpha=s.base.a; m.normal=s.n;
    m.roughness=s.rough; m.metallic=s.metal; m.occlusion=s.ao;
    m.emissive=a.emissive.rgb;
    m.baked=1.;
    m.wetting=s.wetting;
    m.height=s.height;
    return m;
}
void hostSurface(inout Surface s,inout Instance a,float3 position,float3 normal,float4 tangent,float2 uv,float4 color,bool front) {
    MaterialSurface m=hostView(s,a);
    materialSurface(hostInput(a,position,normal,uv,color,front),m);
    if(alphaCut(m.alpha,a)) discard;
    s.base=float4(max(m.color,0.),saturate(m.alpha));
#ifdef EARLY_DEPTH
    // The depth draw kept this pixel. An alpha below the cutoff here would read as an empty one.
    if(command.cutDone!=0) s.base.a=max(s.base.a,a.surface.w);
#endif
    s.n=unit(m.normal);
    // Anisotropic highlights follow the final normal, as in readSurface.
    float3 n=unit(normal);
    s.brush=materialBrush(a.detail,s.n,unit(tangent.xyz-n*dot(n,tangent.xyz)),tangent.w*(front?1:-1));
    s.rough=saturate(m.roughness);
    s.metal=saturate(m.metallic);
    s.ao=saturate(m.occlusion);
#ifdef LOBES
    // The same treatment of the roughness as in readSurface.
    lobeBrush(s.rough,s.brush,s.lobe,a.detail);
    s.lobe.coatMirror=s.lobe.coatRough>=0 && a.detail.z>0 && s.lobe.coatRough<.75*s.rough;
#endif
#ifdef BAKED_LIGHT
    s.baked=max(m.baked,0.);
#endif
    s.wetting=saturate(m.wetting);
    s.height=saturate(m.height);
    a.emissive.rgb=max(m.emissive,0.);
}
