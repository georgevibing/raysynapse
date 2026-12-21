// SPDX-License-Identifier: MIT
// One invocation per output pixel. Record the entire backing texture, including
// the cleared area outside a reduced scene viewport. No previous image is read.
[[vk::binding(8,0)]] RWStructuredBuffer<uint> recorded : register(u3);
uint recordPair(float2 v) { return f32tof16(v.x)|(f32tof16(v.y)<<16u); }

void recordInputs(int2 p) {
    uint2 size=uint2(frame.screen.xy);
#if defined(RECONSTRUCTION) || defined(RECORD_LAYER)
    size=uint2(frame.reserved[2].zw);
#endif
    // The supersized, single-frame spatial references have no temporal input.
    if(size.x>320u || size.y>180u) return;
#ifdef FOUR_SAMPLES
    const uint samples=4u;
#else
    const uint samples=1u;
#endif
    uint count=size.x*size.y*samples;
    uint start=(uint(p.y)*size.x+uint(p.x))*samples;
    [unroll] for(uint k=0;k<samples;++k) {
#ifdef FOUR_SAMPLES
        float4 c=sceneColor.Load(p,k);
        float4 m=motion.Load(p,k);
#else
        float4 c=sceneColor.Load(int3(p,0));
        float4 m=motion.Load(int3(p,0));
#endif
        uint i=start+k;
        // The opaque fixture has unit alpha. Its lossless side channel
        // distinguishes draw zero from clear, even under multisampling.
#ifdef RECORD_COLOUR
        recorded[4u*count+i]=0xffffffffu;
#else
        recorded[4u*count+i]=m.w>0. ? uint(c.a)-1u : 0xffffffffu;
        if(m.w>0.) c.a=1.;
#endif
        recorded[2u*i]=recordPair(c.xy);
        recorded[2u*i+1u]=recordPair(c.zw);
        recorded[2u*(i+count)]=recordPair(m.xy);
        recorded[2u*(i+count)+1u]=recordPair(m.zw);
    }
    if(start==0u) {
        [unroll] for(uint j=0;j<8u;++j) {
#if defined(LINEAR_OUTPUT) && !defined(RECORD_LAYER)
            recorded[5u*count+j]=asuint(exposureStates[j/4u][j%4u]);
#else
            recorded[5u*count+j]=0u;
#endif
        }
    }
}
