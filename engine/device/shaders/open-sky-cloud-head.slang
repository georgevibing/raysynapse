// Quality::openSky, for the map of cloud shadow. See cloudSun in fog.slang.
//        csCloudHead  writes its head, after the texels
//   TURN csCloudTurn  mixes two maps during a change of the weather
#define FOG_PASS 1
#include "types.slang"
#include "fog.slang"
#ifdef TURN
struct CloudTurn { float4 share; }; // x: of the second map. y: texels in one.
[[vk::binding(1,0)]] ConstantBuffer<CloudTurn> turn : register(b1);
[[vk::binding(14,0)]] StructuredBuffer<uint2> before : register(t9);
[[vk::binding(16,0)]] StructuredBuffer<uint2> after : register(t11);
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> mixed : register(u0);
[numthreads(64,1,1)]
void csCloudTurn(uint3 group:SV_GroupID,uint member:SV_GroupIndex) {
    uint i=CLOUD_HEADER+member+64u*(group.x+64u*group.y);
    if(i>=CLOUD_HEADER+uint(turn.share.y)) return;
    uint2 a=before[i], b=after[i];
    float4 low=shadeLow(a), next=shadeLow(b); float high=shadeHigh(a), above=shadeHigh(b);
    float share=evenShare(low.w*high+.1,next.w*above+.1,turn.share.x); // The light of the sky adds about a tenth to that of the sun.
    // Transmission falls with about one over the depth, so depths are mixed by it. A linear mix would stay opaque with
    // a few hundredths of a closed layer.
    float2 deep=1./lerp(1./(1.+low.yz),1./(1.+next.yz),share)-1.;
    mixed[i]=cloudPack(float4(lerp(low.x,next.x,share),deep,lerp(low.w,next.w,share)),lerp(high,above,share));
}
#else
// Mirrors gpu::detail::CloudHead in cloud-work.hpp.
struct CloudHead { uint4 words[4], flash[3]; };
[[vk::binding(1,0)]] ConstantBuffer<CloudHead> head : register(b1);
[[vk::binding(14,0)]] StructuredBuffer<float4> skylight : register(t9); // See csCloudSky.
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> shadowOut : register(u0);

[numthreads(1,1,1)]
void csCloudHead() {
    // A sparse sample of the texels gives the mean share, which applies beyond the map.
    uint n=head.words[1].z; float sum=0.;
    [loop] for(uint i=0u;i<256u;++i) {
        uint2 v=shadowOut[CLOUD_HEADER+(2u*(i&15u)+1u)*(n/32u)+n*((2u*(i>>4u)+1u)*(n/32u))];
        sum+=shadeLow(v).w*shadeHigh(v);
    }
    // Diffuse light that low clouds transmit from all directions, and what they reflect into the air above them.
    bool low=head.words[3].z!=0u;
    float4 grey=low ? skylight[16] : float4(0,0,0,1); float3 above=low ? skylight[17].rgb : 0.;
    shadowOut[0]=head.words[0].xy; shadowOut[1]=head.words[0].zw;
    shadowOut[2]=head.words[1].xy; shadowOut[3]=head.words[1].zw;
    shadowOut[4]=asuint(float2(sum/256.,grey.w)); shadowOut[5]=head.words[2].xy;
    shadowOut[6]=asuint(grey.xy); shadowOut[7]=asuint(float2(grey.z,above.x));
    shadowOut[8]=head.words[3].xy; shadowOut[9]=asuint(above.yz);
    [unroll] for(int k=0;k<3;++k) { shadowOut[FLASH_AT+2*k]=head.flash[k].xy; shadowOut[FLASH_AT+1+2*k]=head.flash[k].zw; }
}
#endif
