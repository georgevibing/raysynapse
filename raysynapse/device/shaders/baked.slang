// Quality::bakedLight, camera programs only (-DBAKED_LIGHT=1, raysynapse_stage_baked_light).
// Matches raysynapse/render/baked.hpp. Vertex values arrive interpolated. A draw's own values
// sit in the three words of its normal matrix that no direction uses, 31 bits in each.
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
uint bakedWord(float f) {
    uint v=asuint(f);
    return (v&0x7fffffu)|((((v>>23)&255u)-1u)<<23)|((v>>31)<<30);
}
// Factor on the baked light for a surface that faces n. It can exceed 1. Equal to 1 when the draw has no lean.
float bakedLean(uint bits,float3 n) {
    int3 lean=int3(bits&63u,(bits>>6)&63u,(bits>>12)&63u)-31;
    return max(0.,1.+dot(float3(lean),n)*(1.5/31.));
}
Baked readBaked(float4 light,float4 lamps,Instance a,float3 n) {
    Baked b;
    b.bounce=light.rgb; b.sky=light.a; b.lamps=lamps;
#ifndef LOBES
#ifndef MATERIAL
    // A lobed material drawn by the stock program holds its lobes in these words.
    [branch] if(a.normal.w.w==1.)
#endif
    {
        uint x=bakedWord(a.normal.x.w), y=bakedWord(a.normal.y.w), z=bakedWord(a.normal.z.w);
        float3 own=float3(x&127u,(x>>7)&127u,(x>>14)&127u)*exp2(float((x>>21)&31u)-22.);
        b.bounce+=own*b.sky*bakedLean((z>>18)|((x>>26)<<13),n);
        b.sky*=float(y&127u)/127.*bakedLean(z&0x3ffffu,n);
        b.lamps*=float4((y>>7)&63u,(y>>13)&63u,(y>>19)&63u,(y>>25)&63u)/63.;
    }
#endif
    b.bounce=max(b.bounce,0.);
    b.sky=saturate(b.sky);
    b.lamps=saturate(b.lamps);
    return b;
}
