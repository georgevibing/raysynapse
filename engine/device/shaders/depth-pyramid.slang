// The farthest depth of every square of a picture, for Quality::virtualGeometry and Quality::occlusionCulling.
// Each level halves the one before. Layout: ../depth-pyramid.hpp.
struct Frame {
    float4 screen;  // Pixels, and 1 with reversed depth.
    uint4 mips[16]; // Start, width, height.
};
[[vk::binding(0,0)]] ConstantBuffer<Frame> frame : register(b0);
[[vk::binding(1,0)]] RWStructuredBuffer<float> pyramid : register(u0);
#ifdef FIRST
#ifdef FOUR_SAMPLES
[[vk::binding(2,0)]] Texture2DMS<float> depth : register(t0);
#else
[[vk::binding(2,0)]] Texture2D<float> depth : register(t0);
#endif
[numthreads(8,8,1)]
void depthPyramid(uint2 p:SV_DispatchThreadID) {
    uint4 mip=frame.mips[0];
    if(any(p>=mip.yz)) return;
    int2 last=int2(frame.screen.xy)-1;
    float farthest=3e38;
    [unroll] for(int i=0;i<4;++i) {
        int2 q=min(int2(2*p)+int2(i&1,i>>1),last);
#ifdef FOUR_SAMPLES
        [unroll] for(int s=0;s<4;++s) { float d=depth.Load(q,s).x; farthest=min(farthest,frame.screen.z>0 ? d : -d); }
#else
        float d=depth.Load(int3(q,0)).x;
        farthest=min(farthest,frame.screen.z>0 ? d : -d);
#endif
    }
    pyramid[mip.x+p.y*mip.y+p.x]=farthest;
}
#else
[[vk::binding(3,0)]] ConstantBuffer<uint4> level : register(b1); // The level that is there.
float finer(uint4 mip,uint2 p) { p=min(p,mip.yz-1); return pyramid[mip.x+p.y*mip.y+p.x]; }
[numthreads(8,8,1)]
void depthPyramid(uint2 p:SV_DispatchThreadID) {
    uint4 from=frame.mips[level.x],to=frame.mips[level.x+1];
    if(any(p>=to.yz)) return;
    pyramid[to.x+p.y*to.y+p.x]=min(min(finer(from,2*p),finer(from,2*p+uint2(1,0))),
                                   min(finer(from,2*p+uint2(0,1)),finer(from,2*p+1)));
}
#endif
