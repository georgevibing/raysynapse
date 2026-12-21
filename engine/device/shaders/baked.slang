// Quality::bakedLight, camera programs only (-DBAKED_LIGHT=1, engine_stage_baked_light).
// Matches engine/render/baked.hpp. Vertex values arrive interpolated. A draw's own values
// sit in the three words of its normal matrix that no direction uses.
struct Baked {
    float3 bounce; // Radiance of a white surface, before exposure.
    float sky;     // Open share of the ambient and environment light.
    float4 lamps;  // Open share of each lights::Light::bakedLamp channel.
};
// Read by localContribution, so the light loop keeps its signature.
static float4 bakedLamps=1.;

float3 bakedBounce(uint v) {
    return float3(v&511u,(v>>9)&511u,(v>>18)&511u)*exp2(float(v>>27)-24.);
}
Baked readBaked(float4 light,float4 lamps,Instance a) {
    Baked b;
    b.bounce=light.rgb; b.sky=light.a; b.lamps=lamps;
#ifndef LOBES
#ifndef MATERIAL
    // A lobed material drawn by the stock program holds its lobes in these words.
    [branch] if(a.normal.w.w==1.)
#endif
    {
        uint x=uint(a.normal.x.w), y=uint(a.normal.y.w), z=uint(a.normal.z.w);
        b.bounce+=bakedBounce(x|(y<<24))*b.sky;
        b.sky*=float((y>>8)&255u)/255.;
        b.lamps*=float4((y>>16)&255u,z&255u,(z>>8)&255u,(z>>16)&255u)/255.;
    }
#endif
    b.bounce=max(b.bounce,0.);
    b.sky=saturate(b.sky);
    b.lamps=saturate(b.lamps);
    return b;
}
