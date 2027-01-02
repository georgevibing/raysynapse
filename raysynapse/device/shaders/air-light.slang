// Sun and lamps at a point in the air, with the shadow maps of the surfaces. Shared by volumetric fog and smoke
// volumes. Include types.slang, constants.slang and medium.slang first.
float fogSquare(float x) { return x*x; }

#include "bounce.slang"
#ifdef SHADOW_PAGES
#include "shadow-pages.slang"
#endif

// The sun shadow the surfaces use: the camera-fitted cascades or nested sun pages when the
// pipeline assigned them, otherwise the sun map around Effects::center. Bilinear, no blur:
// a froxel is already wider than the filter.
float fogSunMap(float3 p) {
    float4 f=frame.filterData;
    if(f.w<0.) return 1.;
    float4 clip=frame.sun.apply(float4(p,1));
    float2 uv=projectUV(clip);
    if(any(uv<=0.)||any(uv>=1.)||clip.z<=0.||clip.z>=1.) return 1.;
    float bias=f.z/(2.*f.y)+1.5/f.x;
    float2 xy=uv*f.x-.5;
    float2 t=frac(xy);
    int2 base=int2(floor(xy));
    float4 lit;
    [unroll] for(int k=0;k<4;++k) {
        int2 texel=clamp(base+int2(k&1,k>>1),0,int(f.x)-1);
        float4 tap=normalDepth.Load(int3(texel,0));
        lit[k]=(tap.w==0.||casterDepth(tap)>=clip.z-bias)?1.:0.;
    }
    return lerp(lerp(lit.x,lit.y,t.x),lerp(lit.z,lit.w,t.x),t.y);
}
float fogSun(float3 p) {
#ifdef SHADOW_PAGES
    if(shadowTable[4]!=0u) return pageVisibility(PAGE_SUN,p,frame.direction.xyz,frame.direction.xyz);
#endif
    return fogSunMap(p);
}
// The sun in the air, before its shadow. The air is in the first light layer, which the layer mask of the sun can
// exclude.
float3 airSun() { return (uint(max(frame.radiance.w-1.,0.))&1u)!=0u ? float3(0) : frame.radiance.rgb; }

// Local lights from the view's clustered list. Mirrors localContribution in lights.slang
// without a surface: irradiance at the point, windowed and coned as the surfaces see it.
[[vk::binding(5,0)]] StructuredBuffer<uint> lightSet : register(t0, space1);
float4 fogRecord(uint offset) {
    return asfloat(uint4(lightSet[offset],lightSet[offset+1],lightSet[offset+2],lightSet[offset+3]));
}
// Irradiance of one lamp on a point facing it, and the direction to it.
float3 airLamp(uint id,float3 p,out float3 direction) {
    direction=float3(0,1,0);
    uint offset=8u+16u*id;
    float4 point=fogRecord(offset);
    float3 delta=point.xyz-p;
    float dist2=dot(delta,delta);
    if(dist2<=0. || (point.w>0. && dist2>=point.w)) return 0;
    // The air is in the first light layer.
    if(frame.radiance.w>0. && (lightSet[offset+15]&0x10000u)!=0u) return 0;
    direction=delta*rsqrt(dist2);
    float4 power=fogRecord(offset+4);
    float weight=1./max(power.w,dist2);
    if(point.w>0.) weight*=fogSquare(saturate(1.-fogSquare(dist2/point.w)));
    float4 cone=fogRecord(offset+8);
    if(cone.w>-1.) {
        float3 ramp=fogRecord(offset+12).xyz;
        float3 chord=direction+cone.xyz;
        float falloff=ramp.z>0. ? (ramp.y-dot(chord,chord))*ramp.z : (dot(-direction,cone.xyz)-cone.w)*ramp.x;
        weight*=fogSquare(saturate(falloff));
        if(weight<=0.) return 0;
    }
#ifdef SHADOW_PAGES
    weight*=pageVisibility(id,p,direction,direction,true);
#endif
    return power.xyz*weight;
}
float3 fogLight(uint id,float3 p,float3 ray,float sigma,float g) {
    float3 direction;
    float3 irradiance=airLamp(id,p,direction);
    return singleScatter(irradiance,0.,sigma,1.,dot(ray,direction),g);
}
