// Lighting of simulated fire and smoke, one program for each define.
//   MEASURE  sums the light of the flame, each part for the nearest of the caller's lamps.
//   SETTLE   converts the sums to values once a step.
//   FOLLOW   sets the brightness of those lamps from the flame, before the list of lamps is read.
//   LIGHT    the light that reaches the smoke: sun, lamps and their shadows, ambient light and the flame.
//            Half the cells on each axis.
#include "types.slang"
#include "constants.slang"
#include "volume.slang"
// Sums for each lamp and for the whole flame, 8 words each: light, place times brightness, brightness, 0.
static const uint FLAMES=5u;
static const float SUM_SCALE=64.;
[[vk::binding(13,0)]] ConstantBuffer<VolumeFrame> volume : register(b1);

#ifdef MEASURE
[[vk::binding(14,0)]] Texture3D<float4> gas : register(t10);
[[vk::binding(15,0)]] SamplerState linearClamp : register(s3);
[[vk::binding(16,0)]] RWStructuredBuffer<Atomic<uint>> sums : register(u0);
groupshared float4 partLight[64];
groupshared float4 partPlace[64];
[numthreads(4,4,4)]
void measureMain(uint3 id:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
    float3 q=2.*float3(id)+1.;
    float4 light=0., place=0.;
    if(all(q<volume.grid.xyz)) {
        float3 emitted=flameLight(volume.look,gas.SampleLevel(linearClamp,q/volume.grid.xyz,0),0.);
        float3 p=q*volume.grid.w;
        uint owner=4u;
        float least=1e9;
        for(uint i=0u;i<uint(volume.follow.x);++i) {
            float3 d=p-volume.near[i].xyz;
            if(dot(d,d)<least) { least=dot(d,d); owner=i; }
        }
        float strength=dot(emitted,float3(.2126,.7152,.0722));
        light=float4(emitted,strength);
        place=float4(p*strength,float(owner));
    }
    partLight[lane]=light;
    partPlace[lane]=place;
    GroupMemoryBarrierWithGroupSync();
    if(lane<FLAMES) {
        float4 a=0.;
        float3 b=0.;
        for(uint i=0u;i<64u;++i) {
            if(lane<4u && uint(partPlace[i].w)!=lane) continue;
            a+=partLight[i];
            b+=partPlace[i].xyz;
        }
        if(a.w>0.) {
            // Fixed-point sums. The cells are small, so they fit in 32 bits.
            [unroll] for(uint k=0u;k<3u;++k) sums[8u*lane+k].add(uint(a[k]*SUM_SCALE+.5));
            [unroll] for(uint k=0u;k<3u;++k) sums[8u*lane+3u+k].add(uint(b[k]*SUM_SCALE+.5));
            sums[8u*lane+6u].add(uint(a.w*SUM_SCALE+.5));
        }
    }
}
#endif

#ifdef SETTLE
[[vk::binding(14,0)]] RWStructuredBuffer<uint> sums : register(u0);
[[vk::binding(15,0)]] RWStructuredBuffer<float4> flames : register(u1); // For each: light, brightness; place, 0
[numthreads(1,1,1)]
void settleMain() {
    float cell=2.*volume.grid.w;
    float share=cell*cell*cell/SUM_SCALE;
    for(uint i=0u;i<FLAMES;++i) {
        float w=float(sums[8u*i+6u]);
        float3 light=float3(float(sums[8u*i]),float(sums[8u*i+1u]),float(sums[8u*i+2u]))*share;
        float3 place=float3(float(sums[8u*i+3u]),float(sums[8u*i+4u]),float(sums[8u*i+5u]))/max(1.,w);
        flames[2u*i]=float4(light,w*share);
        flames[2u*i+1u]=float4(place,0.);
        for(uint k=0u;k<8u;++k) sums[8u*i+k]=0u;
    }
}
#endif

#ifdef FOLLOW
[[vk::binding(14,0)]] StructuredBuffer<float4> flames : register(t10);
[[vk::binding(15,0)]] RWStructuredBuffer<uint> lamps : register(u0);
[numthreads(1,1,1)]
void followMain() {
    // The same picture from a larger box is a brighter lamp: light per metre falls with the scale and the volume grows
    // with its cube.
    float scale=volume.origin.w*volume.origin.w*volume.follow.y;
    for(uint i=0u;i<uint(volume.follow.x);++i) {
        // Only the brightness changes, the colour is the caller's. A thick flame looks more yellow than the light it
        // casts.
        uint at=8u+16u*volume.own[i]+4u;
        float3 own=float3(asfloat(lamps[at]),asfloat(lamps[at+1u]),asfloat(lamps[at+2u]));
        float3 light=own*(flames[2u*i].w*scale/max(1e-12,dot(own,float3(.2126,.7152,.0722))));
        lamps[at]=asuint(light.x);
        lamps[at+1u]=asuint(light.y);
        lamps[at+2u]=asuint(light.z);
    }
}
#endif

#ifdef LIGHT
#include "medium.slang"
#include "air-light.slang"
[[vk::binding(14,0)]] Texture3D<float4> gas : register(t10);
[[vk::binding(15,0)]] SamplerState linearClamp : register(s3);
[[vk::binding(16,0)]] StructuredBuffer<float4> flames : register(t11);
[[vk::binding(17,0)]] [format("rgba16f")] WTexture3D<float4> lightOut : register(u0);
[[vk::binding(18,0)]] [format("rgba16f")] WTexture3D<float4> sideOut : register(u1);

#ifdef OPEN_AIR
// Transmittance of the clouds of the open sky for the sun, or zeros. See cloudSun in fog.slang.
[[vk::binding(19,0)]] StructuredBuffer<uint2> cloudMap : register(t12);
#define FOG_PASS 1
#define AIR_DATA cloudMap
#include "fog.slang"
#endif

float4 gasAt(float3 p) { return gas.SampleLevel(linearClamp,p/(volume.grid.xyz*volume.grid.w),0); }
// Optical depth of the smoke between a point and a light. The steps grow with the distance.
float smokeBefore(float3 p,float3 toLight,float reach) {
    static const float at[5]={1.3,3.4,6.8,12.,20.}, wide[5]={2.2,2.6,4.2,6.4,9.6};
    float3 extent=volume.grid.xyz*volume.grid.w;
    float sum=0.;
    [loop] for(int i=0;i<5;++i) {
        float s=at[i]*volume.grid.w;
        float3 q=p+toLight*s;
        if(s>reach || any(q<0.) || any(q>extent)) break;
        sum+=smokeExtinction(volume.look,gasAt(q))*wide[i]*volume.grid.w;
    }
    return sum;
}
// Approximation of multiple scattering, which penetrates deeper than Beer's law for single scattering.
float dimmed(float depth) { return .74*exp(-depth)+.26*exp(-.24*depth); }

[numthreads(4,4,4)]
void lightMain(uint3 c:SV_DispatchThreadID) {
    float3 n=floor((volume.grid.xyz+1.)*.5);
    if(any(float3(c)>=n)) return;
    float h=volume.grid.w;
    float3 p=(2.*float3(c)+1.)*h;
    float4 here=gasAt(p);
    float most=0.;
    [loop] for(int k=0;k<8;++k) {
        float4 tap=gasAt(p+(float3(k&1,(k>>1)&1,k>>2)*2.-1.)*(1.7*h));
        most=max(most,tap.x*.3+tap.y*.5+tap.z+tap.w);
    }
    most=max(most,here.x*.3+here.y*.5+here.z+here.w);
    if(most<.0015) {
        lightOut.Store(c,float4(0));
        sideOut.Store(c,float4(0));
        return;
    }
    float3 world=volume.origin.xyz+p*volume.origin.w;
    float3 sum=0., side=0.;
    float3 toSun=frame.direction.xyz;
    float3 sunlight=airSun();
    if(any(sunlight>0.)) {
#ifdef OPEN_AIR
        float3 e=sunlight*(fogSun(world)*cloudSun(world,0u)*dimmed(smokeBefore(p,toSun,1e9)));
#else
        float3 e=sunlight*(fogSun(world)*dimmed(smokeBefore(p,toSun,1e9)));
#endif
        sum+=e;
        side+=toSun*dot(e,float3(.2126,.7152,.0722));
    }
    [loop] for(uint i=0u;i<uint(volume.ambient.w);++i) {
        float3 toLamp;
        float3 e=airLamp(volume.lamps[i],world,toLamp);
        if(any(e>0.)) {
            float3 at=fogRecord(8u+16u*volume.lamps[i]).xyz;
            e*=dimmed(smokeBefore(p,toLamp,length(at-world)/volume.origin.w));
            sum+=e;
            side+=toLamp*dot(e,float3(.2126,.7152,.0722));
        }
    }
    // The flame lights its own smoke from its centroid.
    float4 fire=flames[8];
    if(fire.w>0.) {
        float3 d=flames[9].xyz-p;
        float far=length(d);
        float3 e=fire.rgb*(volume.follow.z*dimmed(.6*smokeBefore(p,d/max(far,1e-4),far))/(far*far+.012));
        sum+=e;
        side+=d*(dot(e,float3(.2126,.7152,.0722))/max(far,.05));
    }
    float3 around=volume.ambient.rgb*lerp(.35,1.,exp(-.8*smokeBefore(p,float3(0,1,0),1e9)));
    float all=dot(sum,float3(.2126,.7152,.0722))+12.566371*dot(around,float3(.2126,.7152,.0722));
    lightOut.Store(c,float4(min(sum*.07957747+around,60000.),most));
    sideOut.Store(c,float4(side/max(1e-9,all),here.y));
}
#endif
