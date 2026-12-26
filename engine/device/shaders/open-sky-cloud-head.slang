// Quality::openSky: writes the head of the map of cloud shadow, once its texels are there. See cloudSun in fog.slang.
#define FOG_PASS 1
#include "types.slang"
#include "fog.slang"
// Mirrors gpu::detail::CloudHead in cloud-work.hpp.
struct CloudHead { uint4 words[4]; };
[[vk::binding(1,0)]] ConstantBuffer<CloudHead> head : register(b1);
[[vk::binding(14,0)]] StructuredBuffer<float4> skylight : register(t9); // See csCloudSky.
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> shadowOut : register(u0);

[numthreads(1,1,1)]
void csCloudHead() {
    // One place in many gives the mean share, which holds where the map ends.
    uint n=head.words[1].z; float sum=0.;
    [loop] for(uint i=0u;i<256u;++i) {
        uint2 v=shadowOut[CLOUD_HEADER+(2u*(i&15u)+1u)*(n/32u)+n*((2u*(i>>4u)+1u)*(n/32u))];
        sum+=shadeLow(v).w*shadeHigh(v);
    }
    // Even light that low clouds let through from everywhere, and what they send up into the air above them.
    bool low=head.words[3].z!=0u;
    float4 grey=low ? skylight[16] : float4(0,0,0,1); float3 above=low ? skylight[17].rgb : 0.;
    shadowOut[0]=head.words[0].xy; shadowOut[1]=head.words[0].zw;
    shadowOut[2]=head.words[1].xy; shadowOut[3]=head.words[1].zw;
    shadowOut[4]=asuint(float2(sum/256.,grey.w)); shadowOut[5]=head.words[2].xy;
    shadowOut[6]=asuint(grey.xy); shadowOut[7]=asuint(float2(grey.z,above.x));
    shadowOut[8]=head.words[3].xy; shadowOut[9]=asuint(above.yz);
}
