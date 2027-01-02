// Reflected light changes independently of its receiver. Reuse the compositor
// snapshot between frames, before it is borrowed for this frame's layers.
#include "upscale-bridge.slang"

float3 reflectionLight(float4 reflected) {
    // The existing trace tags planar/contact answers in [2,3]/[4,5] and
    // uses the sign for a transmitting receiver. RGB is physical radiance.
    float confidence=abs(reflected.a);
    confidence=confidence>=4. ? 1. : saturate(confidence>=2. ? confidence-2. : confidence);
    return reflected.rgb*confidence;
}

// RGB-only target writes preserve the receiver depth saved before transmission.
float4 reflectionSnapshot(float4 p:SV_Position):SV_Target0 {
    return float4(reflectionLight(sceneColor.Load(int3(int2(p.xy),0))),0.);
}
[[vk::binding(3,0)]] Texture2D<float4> reflectionBefore : register(t2);

float2 reflectionResponse(float2 pixel,float4 motion,float depthFootprint) {
    if(!(motion.w>0.)) return 0.;
    int2 last=int2(bridge.renderSize)-1,here=int2(pixel);
    // The trace changes its step pattern every frame, and nine neighbours contain all of it. Only light outside of
    // their range counts as changed, because the history averages the pattern itself.
    float3 low=65504.,high=0.;
    [unroll] for(int j=-1;j<=1;j++) [unroll] for(int i=-1;i<=1;i++) {
        float3 light=reflectionLight(sceneColor.Load(int3(clamp(here+int2(i,j),int2(0),last),0)));
        low=min(low,light); high=max(high,light);
    }
    // The snapshot is on the jittered R grid; scene motion has removed jitter.
    int2 start=int2(floor(pixel+(motion.xy-frame.jitter.zw)*float2(bridge.renderSize)));
    // Match the renderer's reprojection tolerance, capped so an adjacent
    // foreground silhouette cannot leak across depths.
    float tolerance=max(min(depthFootprint,.05*motion.z),max(.005,.015*motion.z));
    float3 before=0.;
    float support=0.;
    [unroll] for(int y=-1;y<=1;y++) [unroll] for(int x=-1;x<=1;x++) {
        int2 q=start+int2(x,y);
        if(motion.z>0. && all(q>=0) && all(q<=last)) {
            float4 old=reflectionBefore.Load(int3(q,0));
            if(old.a>0. && abs(old.a-motion.z)<=tolerance) { before+=old.rgb; support+=1.; }
        }
    }
    // A receiver that was hidden or off screen has no history either. FSR rejects it by its depth.
    if(!(support>0.)) return 0.;
    before/=support;
    // Compare physical radiance at this frame's exposure so an exposure step
    // alone never masks a stationary reflection, while sub-visible black noise
    // stays quiet. Remove two half-precision roundings before taking change.
    float gain=frame.reserved[1].x>0. ? frame.reserved[1].x : 1.;
    float3 beforeExposed=before*gain;
    float3 nearest=clamp(beforeExposed,low*gain,high*gain);
    float3 scale=max(float3(.05),max(nearest,beforeExposed));
    float3 difference=max(float3(0),abs(nearest-beforeExposed)/scale-2./1024.);
    float changed=saturate(max(difference.x,max(difference.y,difference.z)));
    // Clamp reactivity to 0.9; T&C releases locks on changing reflections.
    return float2(min(changed,.9),changed);
}

float2 reflectionMask(float4 position:SV_Position):SV_Target0 {
    float4 motion=sceneMotion.Load(int3(int2(position.xy),0));
    // Slang emits a 1.4 module for the high-level derivative intrinsics in
    // this fragment. Keep the same derivatives on Vulkan 1.1.
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    float z=motion.z;
    float dx=spirv_asm { result:$$float = OpDPdx $z; };
    float dy=spirv_asm { result:$$float = OpDPdy $z; };
    return reflectionResponse(position.xy,motion,abs(dx)+abs(dy));
#else
    return reflectionResponse(position.xy,motion,abs(ddx(motion.z))+abs(ddy(motion.z)));
#endif
}
