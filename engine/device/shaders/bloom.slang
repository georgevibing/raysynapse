// Bloom pyramid of gpu::Pipeline (Finish::bloomFilter pyramid). See docs/finish.md.
//
// Linear in light, after Jimenez, "Next Generation Post Processing in Call of Duty:
// Advanced Warfare" (SIGGRAPH 2014): no threshold, a 13-tap downsample made of five
// overlapping 4x4 boxes and a 3x3 tent upsample that adds each level to the next finer
// one. Every step conserves energy and the centroid at each sub-pixel phase, so a
// small source moving by fractions of a pixel keeps the same halo energy. The output
// pass mixes the result into the scene: lerp(scene, bloom, mix), which keeps the
// total light. Edges sample the mirrored image.
//
// Level 0 is half the view's size, rounded up. Each further level halves again.

struct BloomPass {
    float4 source; // xy source size in texels, zw 1 / source size
    float4 target; // xy target size in texels, zw 1 / target size
};
[[vk::binding(0,0)]] ConstantBuffer<BloomPass> bloomPass : register(b0);
[[vk::binding(1,0)]] Texture2D<float4> bloomSource : register(t0);
// The level being finished, at the target's size. Up passes only.
[[vk::binding(2,0)]] Texture2D<float4> bloomDetail : register(t1);
[[vk::binding(3,0)]] [format("rgba16f")] WTexture2D<float4> bloomTarget : register(u0);
[[vk::binding(4,0)]] SamplerState bloomMirror : register(s0);

float3 bloomTap(float2 uv) {
    return bloomSource.SampleLevel(bloomMirror,uv,0).rgb;
}

// The upsample adds up to six levels in RGBA16F. Each downsample tap is held below a sixth of
// the format's largest value, so the sum stays finite. Infinite input is held there too.
static const float bloomBound=65504./6.;
float3 bloomDownTap(float2 uv) {
    return clamp(bloomTap(uv),0.,bloomBound);
}

// Halve the source. Every bilinear tap lands on a texel corner and averages 2x2
// texels. The centre box has weight 1/2 and the four corner boxes 1/8 each: the
// weights each source texel gives the target sum to 1/4 at either parity, and so
// does their first moment about it. Energy and centroid survive the step.
[shader("compute")][numthreads(8,8,1)]
void bloomDown(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=bloomPass.target.xy)) return;
    float2 uv=(float2(id.xy)*2.+1.)*bloomPass.source.zw;
    float2 t=bloomPass.source.zw;
    float3 a=bloomDownTap(uv+t*float2(-2,-2)), b=bloomDownTap(uv+t*float2(0,-2)), c=bloomDownTap(uv+t*float2(2,-2));
    float3 d=bloomDownTap(uv+t*float2(-1,-1)), e=bloomDownTap(uv+t*float2(1,-1));
    float3 f=bloomDownTap(uv+t*float2(-2,0)), g=bloomDownTap(uv), h=bloomDownTap(uv+t*float2(2,0));
    float3 i=bloomDownTap(uv+t*float2(-1,1)), j=bloomDownTap(uv+t*float2(1,1));
    float3 k=bloomDownTap(uv+t*float2(-2,2)), l=bloomDownTap(uv+t*float2(0,2)), m=bloomDownTap(uv+t*float2(2,2));
    float3 sum=(d+e+i+j)*(.5/4.)+((a+b+f+g)+(b+c+g+h)+(f+g+k+l)+(g+h+l+m))*(.125/4.);
    bloomTarget.Store(id.xy,float4(sum,1));
}

// 3x3 tent over the coarser level, at a point given in its own texels' uv. Filtered, it reaches four
// texels an axis with the weights 1-f, 2-f, 1+f and f, over 4. Two filtered samples an axis give those.
float3 bloomTent(float2 uv,float2 texel) {
    float2 at=uv/texel-.5, base=floor(at), f=at-base;
    float2 a=(base-.5+(2.-f)/(3.-2.*f))*texel, b=(base+1.5+f/(1.+2.*f))*texel;
    float2 share=(3.-2.*f)*.25;
    return lerp(lerp(bloomTap(b),bloomTap(float2(a.x,b.y)),share.x),
                lerp(bloomTap(float2(b.x,a.y)),bloomTap(a),share.x),share.y);
}

// Finish a level: its own downsample plus the tent-filtered coarser sum. A target
// texel centre lies at half its coordinate in the coarser level.
[shader("compute")][numthreads(8,8,1)]
void bloomUp(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=bloomPass.target.xy)) return;
    float2 uv=(float2(id.xy)+.5)*.5*bloomPass.source.zw;
    float3 sum=bloomDetail.Load(int3(int2(id.xy),0)).rgb+bloomTent(uv,bloomPass.source.zw);
    bloomTarget.Store(id.xy,float4(sum,1));
}
