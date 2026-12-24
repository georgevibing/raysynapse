// Quality::occlusionCulling. The graphics card tests the box of every object against the depth of what the first
// round drew and counts, for each later draw, the copies that show. The order of the objects never changes, so the
// picture is the one that all of them draw. Lists, limits and the processor's part: ../hidden.hpp.
#include "types.slang"

struct Frame {
    Transform now; // The camera of this frame.
    float4 screen; // Pixels, and 1 with reversed depth.
    uint4 sizes;   // Boxes, and words of bits with one bit for each object of the scene.
    uint4 mips[16]; // Of the pyramid: start, width, height.
};
[[vk::binding(0,0)]] ConstantBuffer<Frame> frame : register(b0);
static const uint DRAWN=0,ADDED=1,SHOWS=2,PARTS=3; // The words of bits: hidden::Part.

// How many objects before the first of a word show, and the bits of the word. One list for the second round, and
// one for it and the first together.
uint placeOf(uint both,uint id) { return both*frame.sizes.y+(id>>5); }
uint below(uint id) { return (1u<<(id&31))-1; }

#ifdef TEST
struct Box { float4 center,reach; }; // The number of the object and its triangles are in w.
[[vk::binding(1,0)]] StructuredBuffer<Box> boxes : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<float> pyramid : register(t1);
[[vk::binding(4,0)]] RWStructuredBuffer<Atomic<uint>> bits : register(u0);
#include "occluded.slang"

bool hidden(Transform vp,float3 center,float3 reach) {
    if(frame.mips[0].y==0) return false;
    float4 c=vp.apply(float4(center,1)),x=vp.x*reach.x,y=vp.y*reach.y,z=vp.z*reach.z;
    float2 lo=3e38,hi=-3e38;
    float front=-3e38;
    [unroll] for(uint i=0;i<8;++i) {
        float4 p=c+((i&1)!=0 ? x : -x)+((i&2)!=0 ? y : -y)+((i&4)!=0 ? z : -z);
        // A box that reaches behind the camera covers more than its corners do.
        if(!(p.w>1e-4)) return false;
        float3 at=p.xyz/p.w;
        lo=min(lo,float2(at.x,-at.y)); hi=max(hi,float2(at.x,-at.y));
        front=max(front,frame.screen.z>0 ? at.z : -at.z);
    }
    float farthest=farthestIn((lo*.5+.5)*frame.screen.xy-.01,(hi*.5+.5)*frame.screen.xy+.01);
    // A face of the box can lie in the surface that is there already. Rounding must not hide it.
    return front<farthest-1e-5*abs(farthest)-1e-7;
}
[numthreads(64,1,1)]
void hiddenTest(uint i:SV_DispatchThreadID) {
    if(i>=frame.sizes.x) return;
    Box box=boxes[i];
    uint id=asuint(box.center.w),bit=1u<<(id&31),words=frame.sizes.y;
    bool drawn=(bits[DRAWN*words+(id>>5)].load()&bit)!=0;
    if(!hidden(frame.now,box.center.xyz,box.reach.xyz)) {
        bits[SHOWS*words+(id>>5)].or(bit);
        if(!drawn) bits[ADDED*words+(id>>5)].or(bit);
    } else if(!drawn) {
        bits[PARTS*words].add(1);
        bits[PARTS*words+1].add(asuint(box.reach.w));
    }
}
#endif

#ifdef STARTS
[[vk::binding(3,0)]] RWStructuredBuffer<uint2> starts : register(u1);
[[vk::binding(4,0)]] StructuredBuffer<uint> bits : register(t3);
uint word(uint both,uint i) { return bits[ADDED*frame.sizes.y+i]|(both!=0 ? bits[DRAWN*frame.sizes.y+i] : 0); }
[numthreads(64,1,1)]
void hiddenStarts(uint i:SV_DispatchThreadID) {
    if(i>=frame.sizes.y) return;
    [unroll] for(uint both=0;both<2;++both) {
        uint before=0;
        [loop] for(uint j=0;j<i;++j) before+=countbits(word(both,j));
        starts[both*frame.sizes.y+i]=uint2(before,word(both,i));
    }
}
#endif

#ifdef DRAWS
struct Command {
    uint4 run;       // The first object, how many follow each other, where their list starts, and which list.
    uint4 triangles; // First index and how many.
};
[[vk::binding(3,0)]] StructuredBuffer<uint2> starts : register(t2);
[[vk::binding(5,0)]] StructuredBuffer<Command> commands : register(t4);
[[vk::binding(6,0)]] RWStructuredBuffer<uint> objects : register(u2);
[[vk::binding(7,0)]] RWStructuredBuffer<uint> args : register(u3);
uint before(uint both,uint id) { uint2 s=starts[placeOf(both,id)]; return s.x+countbits(s.y&below(id)); }
// One group for each draw.
[numthreads(64,1,1)]
void hiddenDraws(uint which:SV_GroupID,uint thread:SV_GroupIndex) {
    Command c=commands[which];
    uint both=c.run.w,first=before(both,c.run.x);
    [loop] for(uint i=thread;i<c.run.y;i+=64) {
        uint id=c.run.x+i;
        uint2 s=starts[placeOf(both,id)];
        if((s.y>>(id&31)&1)!=0) objects[c.run.z+s.x+countbits(s.y&below(id))-first]=id;
    }
    if(thread!=0) return;
    args[5*which]=c.triangles.y;
    args[5*which+1]=before(both,c.run.x+c.run.y)-first;
    args[5*which+2]=c.triangles.x;
    args[5*which+3]=0;
#ifdef WEB
    args[5*which+4]=0; // The draw binds its part of the list.
#else
    args[5*which+4]=c.run.z;
#endif
}
#endif
