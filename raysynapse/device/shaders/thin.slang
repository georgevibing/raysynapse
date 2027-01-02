// The camera attachments are free after reconstruction. They now hold
// output-sized premultiplied light and the thin foreground's own motion.
// Compare each covered sample against the resolved axial depth, before
// display mapping. Leave uncovered pixels and opaque history untouched.
#include "types.slang"
#include "constants.slang"
#include "display.slang"
#ifdef FOUR_SAMPLES
[[vk::binding(1,0)]] Texture2DMS<float4,4> foreground : register(t0);
[[vk::binding(2,0)]] Texture2DMS<float4,4> velocity : register(t1);
#else
[[vk::binding(1,0)]] Texture2D<float4> foreground : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> velocity : register(t1);
#endif
[[vk::binding(3,0)]] Texture2D<float4> background : register(t2);

float4 psThin(float4 position:SV_Position):SV_Target {
    int2 p=int2(position.xy);
    float4 base=background.Load(int3(p,0));
    float4 layer=0.;
#ifdef FOUR_SAMPLES
    [unroll] for(int k=0;k<4;++k) {
        float z=velocity.Load(p,k).w;
        if(z>0. && (base.a<=0. || z<=base.a)) layer+=foreground.Load(p,k)*.25;
    }
#else
    // Previous depth is unnecessary after reconstruction. Z now holds
    // current depth and W the second band. Motion XY is unchanged.
    float2 data=velocity.Load(int3(p,0)).zw;
    if(data.x>0. && (base.a<=0. || data.x<=base.a)) {
        layer=foreground.Load(int3(p,0));
        float coverage=.5*(data.y+layer.a);
        layer.rgb*=coverage/max(1.e-7,layer.a);
        layer.a=coverage;
    }
#endif
    if(layer.a<=0.) discard;
    float3 value=base.rgb*(1.-layer.a)+layer.rgb/frame.reserved[1].w;
    float3 exposed=max(0.,value*frame.ambientExposure.w);
#ifdef LINEAR_OUTPUT
    return float4(exposed,dot(exposed,float3(.2126,.7152,.0722)));
#else
    return float4(frame.finishBloom.z>0. ? toFinishedDisplay(exposed,frame.finishTone) : toDisplay(exposed),1.);
#endif
}
