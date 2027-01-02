// SPDX-License-Identifier: MIT
// Optional single-sample D3D12 resolve. All four textures are the ordinary resolve inputs
// and its unmodified history output. No change to temporal feedback or GI transport.
#include "display.slang"
#include "types.slang"
#include "constants.slang"

Texture2D<float4> radiance : register(t0);
Texture2D<float4> velocity : register(t1);
Texture2D<float4> prior : register(t2);
Texture2D<float4> current : register(t3);
RWStructuredBuffer<uint> ranks : register(u0);

float brightness(float3 linear) {
    float3 codes=round(255.*saturate(toFinishedDisplay(max(0.,linear*frame.ambientExposure.w),frame.finishTone)));
    return dot(codes,float3(.2126,.7152,.0722));
}

// Share the halo across 64 scoring lanes. Pad partial tiles with zero gradient.
groupshared float light[100], totals[64], deltaPeak[64];
[numthreads(8,8,1)]
void scoreTiles(uint3 group:SV_GroupID,uint3 thread:SV_DispatchThreadID,uint id:SV_GroupIndex) {
    uint2 size=uint2(frame.reserved[2].zw);
    [loop] for(uint j=id;j<100u;j+=64u) {
        int2 p=clamp(int2(group.xy*8)+int2(j%10,j/10)-1,0,int2(size)-1);
        light[j]=brightness(current.Load(int3(p,0)).rgb);
    }
    GroupMemoryBarrierWithGroupSync();
    uint i=(id/8+1)*10+id%8+1;
    float y=light[i];
    float sum=abs(y-light[i-1])+abs(y-light[i+1])+abs(y-light[i-10])+abs(y-light[i+10]);
    // A tile can use more display contrast only after its previous samples agree.
    // Compare at fixed output coordinates. A moving receiver is handled separately.
    bool valid=all(thread.xy<size);
    float4 old=prior.Load(int3(min(thread.xy,size-1u),0));
    float diff=abs(y-brightness(old.rgb*abs(frame.temporal.w)));
    deltaPeak[id]=valid && old.w>0. ? diff : 0.;
    totals[id]=valid ? sum : 0.;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for(uint stride=32;stride>0;stride>>=1) {
        if(id<stride) {
            totals[id]+=totals[id+stride];
            deltaPeak[id]=max(deltaPeak[id],deltaPeak[id+stride]);
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if(id==0) {
        uint2 center=min(group.xy*8+4,size-1u);
        int2 site=int2((float2(center)+.5)*frame.screen.xy/float2(size)+frame.jitter.xy*frame.screen.xy);
        float4 v=velocity.Load(int3(clamp(site,0,int2(frame.screen.xy)-1),0));
        float strength=(v.z>0. && v.w>0.) ? 1.-smoothstep(.015,.25,length(v.xy*float2(size))) : 0.;
        // Preserve the spatial ranking in motion. On a stationary receiver, give
        // priority to a large temporal disagreement and withhold the detail gain.
        totals[0]+=256.*strength*min(128.,deltaPeak[0]*2.);
        strength*=1.-smoothstep(1.,5.,deltaPeak[0]);
        // Bits 20..29 carry confidence independently of the low byte used for ranking.
        // Even the largest supported grid uses fewer than 151000 scratch words.
        ranks[group.y*((size.x+7)/8)+group.x]=min(255u,uint(totals[0]/256.))|(uint(1023.*strength)<<20);
    }
}

// A descending histogram finds the top 2%. The second scan assigns each lane
// disjoint ranges for tiles above the cutoff and for the earliest ties.
groupshared uint hist[256], prefix[256],cut,needed;
[numthreads(256,1,1)]
void selectTiles(uint lane:SV_GroupIndex) {
    uint2 size=uint2(frame.reserved[2].zw);
    uint n=((size.x+7)/8)*((size.y+7)/8);
    uint k=n/50, lo=lane*n/256, hi=(lane+1)*n/256;
    hist[lane]=0;
    GroupMemoryBarrierWithGroupSync();
    [loop] for(uint j=lane;j<n;j+=256)InterlockedAdd(hist[ranks[j]&255u],1u);
    GroupMemoryBarrierWithGroupSync();
    uint same=hist[lane];
    [unroll] for(uint h=1;h<256;h*=2){
        uint add=lane+h<256?hist[min(255u,lane+h)]:0;
        GroupMemoryBarrierWithGroupSync();
        hist[lane]+=add;
        GroupMemoryBarrierWithGroupSync();
    }
    uint above=hist[lane]-same;
    if(above<k && hist[lane]>=k){cut=lane;needed=k-above;}
    GroupMemoryBarrierWithGroupSync();
    // One 16-bit count per category. The host limits the grid to 65535 tiles.
    // Contiguous strips make the cutoff deterministic even when all tiles tie.
    uint both=0;
    [loop] for(uint i=lo;i<hi;++i){
        uint key=ranks[i]&255u;
        both+=key>cut?1u:(key==cut?65536u:0u);
    }
    prefix[lane]=both;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for(uint s=1;s<256;s*=2){
        uint add=lane>=s?prefix[max(lane,s)-s]:0;
        GroupMemoryBarrierWithGroupSync();
        prefix[lane]+=add;
        GroupMemoryBarrierWithGroupSync();
    }
    uint prior=prefix[lane]-both, gt=prior&65535u, eq=prior>>16;
    [loop] for(uint i=lo;i<hi;++i){
        uint key=ranks[i]&255u;
        if(key>cut)ranks[n+gt++]=i;
        else if(key==cut && eq<needed)ranks[n+k-needed+eq++]=i;
    }
}

#ifdef SELECT_WAVE
// On fixed 32-lane hardware the ballot of a wave is a full 32-bit mask.
// Each lane walks four masks in order. At most 65535 tiles need 2048 masks.
// Ties at the threshold keep exactly the same raster order as selectTiles.
groupshared uint2 masks[2048];
groupshared uint waveCount, counts[512];
[numthreads(512,1,1)]
void selectWave(uint lane:SV_GroupIndex) {
    uint2 size=uint2(frame.reserved[2].zw);
    uint n=((size.x+7)/8)*((size.y+7)/8), k=n/50;
    if(lane==0) waveCount=0;
    if(lane<256) hist[lane]=0;
    GroupMemoryBarrierWithGroupSync();
    // Lane indices need not coincide with group indices. Allocate disjoint
    // 32-tile strips to the waves before using bit positions as offsets.
    uint wave=0;
    if(WaveIsFirstLane()) InterlockedAdd(waveCount,1u,wave);
    uint start=WaveReadLaneFirst(wave)*32+WaveGetLaneIndex();
    [loop] for(uint j=start;j<n;j+=512) {
        uint key=ranks[j]&255u;
        uint peers=WaveMatch(key).x;
        if(WaveGetLaneIndex()==firstbitlow(peers)) InterlockedAdd(hist[key],countbits(peers));
    }
    GroupMemoryBarrierWithGroupSync();
    uint same=lane<256 ? hist[min(lane,255u)] : 0;
    [unroll] for(uint h=1;h<256;h*=2) {
        uint add=lane+h<256 ? hist[min(255u,lane+h)] : 0;
        GroupMemoryBarrierWithGroupSync();
        if(lane<256) hist[lane]+=add;
        GroupMemoryBarrierWithGroupSync();
    }
    if(lane<256) {
        uint above=hist[lane]-same;
        if(above<k && hist[lane]>=k) { cut=lane; needed=k-above; }
    }
    GroupMemoryBarrierWithGroupSync();
    [loop] for(uint j=start;j<((n+511)/512)*512;j+=512) {
        uint key=j<n ? ranks[j]&255u : 0u;
        uint2 votes=uint2(WaveActiveBallot(j<n && key>cut).x,WaveActiveBallot(j<n && key==cut).x);
        if(WaveIsFirstLane()) masks[j/32]=votes;
    }
    GroupMemoryBarrierWithGroupSync();
    uint2 bucket[4];
    uint both=0;
    [unroll] for(uint b=0;b<4;++b) {
        uint word=4*lane+b;
        uint2 bits=word*32<n ? masks[word] : uint2(0,0);
        both+=countbits(bits.x)+(countbits(bits.y)<<16u);
        bucket[b]=bits;
    }
    counts[lane]=both;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for(uint s=1;s<512;s*=2) {
        uint add=lane>=s ? counts[max(lane,s)-s] : 0;
        GroupMemoryBarrierWithGroupSync();
        counts[lane]+=add;
        GroupMemoryBarrierWithGroupSync();
    }
    uint before=counts[lane]-both, gt=before&65535u, eq=before>>16;
    [unroll] for(uint b=0;b<4;++b) {
        uint2 bits=bucket[b];
        uint first=(4*lane+b)*32;
        [loop] while(bits.x!=0u) {
            ranks[n+gt++]=first+firstbitlow(bits.x);
            bits.x&=bits.x-1;
        }
        [loop] while(bits.y!=0u && eq<needed) {
            ranks[n+k-needed+eq++]=first+firstbitlow(bits.y);
            bits.y&=bits.y-1;
        }
    }
}
#endif

// Revisit a current raster sample only on selected tiles. No ray query or additional shading.
// Limit the correction toward the prior unmodified luma at this pixel. Final quantization, sky
// correction and changing tile membership can still change consecutive displayed steps.
[numthreads(8,8,1)]
void sampleTiles(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID) {
    uint2 size=uint2(frame.reserved[2].zw), tiles=(size+7)/8;
    uint count=tiles.x*tiles.y;
    uint tile=ranks[count+group.x];
    uint2 pixel=uint2(tile%tiles.x,tile/tiles.x)*8+local.xy;
    if(any(pixel>=size)) return;
    uint address=count+count/50+group.x*64;
    // Each winner replaces just the low bits with its offset into the 64-word sample blocks.
    if(all(local.xy==0u)) ranks[tile]=(ranks[tile]&0xfff00000u)|(address+256);
    uint slot=address+local.y*8+local.x;
    ranks[slot]=0;
    float2 uv=(float2(pixel)+.5)/float2(size)+frame.jitter.xy;
    int2 site=int2(floor(uv*frame.screen.xy));
    if(any(site<0) || any(site>=int2(frame.screen.xy))) return;
    float4 v=velocity.Load(int3(site,0));
    float4 old=prior.Load(int3(pixel,0)), now=current.Load(int3(pixel,0));
    if(v.z<=0. || v.w<=0. || old.w<=0. || now.w<=0.) return;
    if(abs(now.w-v.w)>max(.005,.015*min(now.w,v.w))) return;
    float fresh=brightness(radiance.Load(int3(site,0)).rgb/frame.reserved[1].w);
    float recent=brightness(now.rgb);
    float step=brightness(old.rgb*abs(frame.temporal.w))-recent;
    float2 speed=v.xy*float2(size);
    float steady=1.-smoothstep(.015,.25,length(speed));
    // Limit a stationary flash even when the centre sample is itself an outlier.
    float shift=clamp(.25*(fresh-recent)+steady*.20*step,-4.75,4.75);
    ranks[slot]=asuint(clamp(shift,min(0.,step),max(0.,step)));
}
