// Quality::virtualGeometry. Traverses the cluster trees of all objects on the GPU, for every shadow page at once and
// then for the camera, and writes one index list for each group of draws. Lists, limits and the CPU reference:
// ../clusters.hpp. Mesh data: ../../render/clusters.hpp.
#include "types.slang"

struct View {
    Transform vp;
    float4 sides;  // Lengths of the normals of the planes x + w, w - x, y + w and w - y, for the radius of a sphere.
    float4 depths; // The planes z and w - z, then pixels for a unit at clip w 1, and the length of w.
};
static const uint VIEWS=512;
struct Frame {
    uint4 sizes;   // Bins, triangles that fit, visible clusters that fit, samples of a pixel.
    uint4 lists;   // Where the groups, the later records and the later clusters start in items, and end.
    uint4 tree;    // Where the meshes, the records and the page table start in tree, in uint4. The target triangle count
                   // while the error is at most SPARED times the requested one.
    uint4 asks;    // Where the pages start in counters, 0 while all of them are resident. Then where the matrices of
                   // the bodies start in tree, and two floats: Lists::sure(), 0 for shadows.
    float4 screen; // Drawn pixels or texels, 1 with reversed depth, and 1 when the depth of the last frame is valid. -1 for
                   // shadows, which have one round.
    uint4 mips[16]; // Of the pyramid: start, width, height.
    Transform before; // The camera a frame ago.
    View views[VIEWS];
};
[[vk::binding(0,0)]] ConstantBuffer<Frame> frame : register(b0);

// The CPU test passes a plain number. See tools/cluster-steps.
#ifndef COUNTER
#define COUNTER Atomic<uint>
#endif
// Numbers in `counters`. ../clusters.hpp has the same list.
static const uint QUEUE_FROM=0,QUEUE_COUNT=1,QUEUE_NEXT=2,QUEUE_TAIL=3;
static const uint GROUP_FROM=4,GROUP_COUNT=5,GROUP_NEXT=6,GROUP_TAIL=7;
static const uint LATER_RECORDS=8,LATER_CLUSTERS=9;
static const uint DRAWN_FROM=10,DRAWN_COUNT=11,DRAWN_TAIL=12,TRIANGLES=13;
static const uint ROUND=14; // 0, then 1 for what the first round found hidden.
static const uint FULL=15;  // One bit for each list that was too short.
static const uint COARSER=16; // A float: factor on the requested error that makes everything fit.
static const float SPARED=3;  // Limit of that factor for shadows, against self-shadowing.
static const uint QUEUE_BASE=17,GROUP_BASE=18; // The tails when the frame began.
static const uint TRIES=19; // Number of restarts of a round.
static const uint SERIAL=20; // The number of the frame, for the processor.
static const uint SEEDS=21;  // Entries of the first queue, for the processor.
static const uint SHOWN=22;  // Triangles that the draws got, for the processor.
static const uint LACKED=23; // Clusters drawn in place of finer ones that are not resident, for the processor.
static const uint TRIED=24;  // A float: the error of the try before the one that uses the coarsest level of everything, for the processor.
static const uint BINS=25;
static const float LAST=1e12; // The error of that last try.
// Offsets in `args`, in words.
static const uint RECORD_ARGS=0,GROUP_ARGS=4,LATER_ARGS=8,INDEX_ARGS=12;
// Copies of the counters that every thread of a step reads. In a browser on Direct3D each read of an atomic is compiled
// to a write, which serializes the threads.
static const uint NOW=16,NOW_QUEUE_FROM=16,NOW_QUEUE_COUNT=17,NOW_GROUP_FROM=18,NOW_GROUP_COUNT=19,NOW_LATER=20,NOW_ROUND=21,NOW_COARSER=22;
static const uint NOW_DRAWN_FROM=16,NOW_DRAWN_COUNT=17; // For clusterIndices, which reads none of the others above NOW_ROUND.
static const uint DRAW_ARGS=24;
static const uint WIDE=32768; // A browser dispatches at most 65535 groups along an axis.
static const uint GROUP=0x80000000u,NONE=0xffffffffu;

struct Entry {
    uint4 place;  // Instance, mesh, bits, and a float: how far its shader moves a corner, in mesh units. Above the
                  // bits is the first joint of a body among the matrices.
    float4 scale; // Its error in pixels and in shadow texels, its size, and its size a frame ago.
};
static const uint MIRRORED=1,BOTH_SIDES=2,WHOLE=4; // Bits of an entry. WHOLE draws all triangles of a cluster.
struct Mesh {
    float4 grid;   // Origin and step of its corners.
    uint4 records; // The first record, the roots, steps down the tree, and the first place in the page table.
    uint joints;   // For a body, where its joints start in tree, in words: how many it has, a place for each record, lists.
};
struct Record { float4 bounds,sphere; uint4 rest; };
struct Drawn {
    uint4 place; // Instance, first corner in pool, a number that stays the same, view and the bits above it.
    float4 grid; // Origin and step of its mesh.
    uint4 draw;  // Bin and mirrored, triangles and corners, first triangle in pool, and for a body its matrices in
                 // tree, with the joints of a corner << 28.
};

#if defined(RECORDS) || defined(CLUSTERS_PASS) || defined(LATER)
[[vk::binding(1,0)]] StructuredBuffer<Instance> instances : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<uint4> tree : register(t1);
[[vk::binding(3,0)]] StructuredBuffer<uint> pool : register(t2);
[[vk::binding(4,0)]] StructuredBuffer<float> pyramid : register(t3);
[[vk::binding(5,0)]] RWStructuredBuffer<COUNTER> counters : register(u0);
[[vk::binding(6,0)]] RWStructuredBuffer<uint4> items : register(u1);
[[vk::binding(7,0)]] RWStructuredBuffer<Drawn> drawn : register(u2);
[[vk::binding(12,0)]] StructuredBuffer<uint> now : register(t7); // The start of `args`.

Entry entryAt(uint i) { Entry e; e.place=tree[2*i]; e.scale=asfloat(tree[2*i+1]); return e; }
Mesh meshAt(uint i) {
    uint at=frame.tree.x+3*i;
    Mesh m; m.grid=asfloat(tree[at]); m.records=tree[at+1]; m.joints=tree[at+2].w; return m;
}
Record recordAt(uint i) {
    uint at=frame.tree.y+3*i;
    Record r; r.bounds=asfloat(tree[at]); r.sphere=asfloat(tree[at+1]); r.rest=tree[at+2]; return r;
}
// Offset of a page in pool, or NONE while it is not resident.
uint pageAt(uint page) { return tree[frame.tree.z+(page>>2)][page&3]; }
uint treeWord(uint i) { return tree[i>>2][i&3]; }

// The joints that a sphere follows. A skinned corner lies between its positions under each of its joints, so every test
// uses all of them. Mirrored by raysynapse/assets/cluster-skin.mjs.
struct Joints {
    uint count; // Zero for a sphere without joints.
    uint at;    // The word where their numbers start, two in each, or NONE for all joints of the body.
    uint first; // The matrices of the body in tree.
    bool paged; // Those words are in pool.
};
Joints jointsAt(Entry e,Mesh m,uint at,uint count,bool paged) {
    Joints j;
    j.count=j.first=0;
    j.at=NONE;
    j.paged=paged;
    [branch] if(m.joints!=0) {
        j.first=frame.asks.y+6*(e.place.z>>8);
        j.count=count>0 ? count : treeWord(m.joints)&0xffffu; // Zero: all joints of the body.
        if(count>0) j.at=at;
    }
    return j;
}
Joints jointsOf(Entry e,Mesh m,uint record) {
    uint word=0;
    [branch] if(m.joints!=0) word=treeWord(m.joints+1+record-m.records.x);
    return jointsAt(e,m,m.joints+1+(word&0xffffffu),word>>24,false);
}
// Position of a sphere of the mesh under one of them, and its largest stretch. As ErrorScale::stretch.
float4 moved(Joints j,uint i,float4 s,out float longer) {
    uint number=i;
    [branch] if(j.at!=NONE) {
        uint word=0;
        [branch] if(j.paged) word=pool[j.at+(i>>1)]; else word=treeWord(j.at+(i>>1));
        number=(word>>(16*(i&1)))&0xffffu;
    }
    uint at=j.first+6*number;
    float4 x=asfloat(tree[at]),y=asfloat(tree[at+1]),z=asfloat(tree[at+2]);
    float xy=abs(dot(x.xyz,y.xyz)),xz=abs(dot(x.xyz,z.xyz)),yz=abs(dot(y.xyz,z.xyz));
    longer=sqrt(max(dot(x.xyz,x.xyz)+xy+xz,max(xy+dot(y.xyz,y.xyz)+yz,xz+yz+dot(z.xyz,z.xyz))));
    return float4(x.xyz*s.x+y.xyz*s.y+z.xyz*s.z+float3(x.w,y.w,z.w),s.w*longer);
}

float4 sphereOf(Transform world,float stretch,float4 local) {
    return float4(world.apply(float4(local.xyz,1)).xyz,local.w*stretch);
}
// Whether the error of a sphere is below the visible limit. As ErrorScale in ../../render/error-scale.hpp.
bool fits(View v,float4 s,float error) {
    float w=v.vp.apply(float4(s.xyz,1)).w,spread=v.depths.w*s.w;
    float depth=w-spread>0 ? w-spread : w+spread<0 ? -(w+spread) : 0;
    return min(error,1e28)*v.depths.z<=depth;
}
bool outside(View v,float4 s) {
    float4 p=v.vp.apply(float4(s.xyz,1));
    return any(float4(p.w+p.x,p.w-p.x,p.w+p.y,p.w-p.y)<-s.w*v.sides) || any(float2(p.z,p.w-p.z)<-s.w*v.depths.xy);
}
// The same for a sphere that follows joints: all positions have to lie behind one plane.
bool outside(View v,Entry e,float4 local,Joints j) {
    Transform world=instances[e.place.x].world;
    float4 sides=-3e38;
    float2 depths=-3e38;
    [loop] for(uint i=0;i<j.count;++i) {
        float longer;
        float4 s=sphereOf(world,e.scale.z,moved(j,i,local,longer)),p=v.vp.apply(float4(s.xyz,1));
        sides=max(sides,float4(p.w+p.x,p.w-p.x,p.w+p.y,p.w-p.y)+s.w*v.sides);
        depths=max(depths,float2(p.z,p.w-p.z)+s.w*v.depths.xy);
    }
    return any(sides<0) || any(depths<0);
}
// Range of clip depth of a sphere under its joints, and its largest stretch.
float3 reaches(View v,Entry e,float4 local,Joints j) {
    Transform world=instances[e.place.x].world;
    float3 to=float3(3e38,-3e38,0);
    [loop] for(uint i=0;i<j.count;++i) {
        float longer;
        float4 s=sphereOf(world,e.scale.z,moved(j,i,local,longer));
        float w=v.vp.apply(float4(s.xyz,1)).w,spread=v.depths.w*s.w;
        to=float3(min(to.x,w-spread),max(to.y,w+spread),max(to.z,longer));
    }
    return to;
}
#include "occluded.slang"
// Whether the depth in the pyramid hides a sphere. The bounds are exact for every projection.
bool hidden(Transform vp,float4 s) {
    float4 p=vp.apply(float4(s.xyz,1));
    float3 rw=float3(vp.x.w,vp.y.w,vp.z.w);
    float nearest=p.w-s.w*length(rw);
    if(nearest<=0 || frame.mips[0].y==0) return false;
    float3 at=p.xyz/p.w,reach=s.w/nearest*float3(length(float3(vp.x.x,vp.y.x,vp.z.x)-at.x*rw),
                                                 length(float3(vp.x.y,vp.y.y,vp.z.y)-at.y*rw),
                                                 length(float3(vp.x.z,vp.y.z,vp.z.z)-at.z*rw));
    float2 lo=(float2(at.x-reach.x,-at.y-reach.y)*.5+.5)*frame.screen.xy,hi=(float2(at.x+reach.x,-at.y+reach.y)*.5+.5)*frame.screen.xy;
    float front=frame.screen.z>0 ? at.z+reach.z : reach.z-at.z;
    return front<farthestIn(lo,hi);
}
// Culls what the view does not see. In the first round, `later` is set when the depth of the last frame hides it.
// Bodies have no occlusion culling.
bool gone(uint view,Entry e,float4 bounds,Joints j,out bool later) {
    later=false;
    [branch] if(j.count>0) return outside(frame.views[view],e,bounds,j);
    Instance a=instances[e.place.x];
    bounds.w+=asfloat(e.place.w);
    float4 s=sphereOf(a.world,e.scale.z,bounds);
    if(outside(frame.views[view],s)) return true;
    if(view!=0) return false;
    if(now[NOW_ROUND]!=0) return hidden(frame.views[0].vp,s);
    later=frame.screen.w>0 && hidden(frame.before,sphereOf(a.previous,e.scale.w,bounds));
    return false;
}
bool replaced(uint view,Entry e,float4 sphere,float error,Joints j) {
    if(and(error<1e20,asfloat(now[NOW_COARSER])>=LAST)) return true; // Also around the eye, where no error is small enough.
    float seen=error*(view==0 ? e.scale.x : e.scale.y)/asfloat(now[NOW_COARSER]);
    [branch] if(j.count>0) {
        float3 to=reaches(frame.views[view],e,sphere,j);
        return min(seen*to.z,1e28)*frame.views[view].depths.z<=(to.x>0 ? to.x : to.y<0 ? -to.y : 0);
    }
    sphere.w+=asfloat(e.place.w);
    return fits(frame.views[view],sphereOf(instances[e.place.x].world,e.scale.z,sphere),seen);
}
void full(uint list) { counters[FULL].or(1u<<list); }
// Requests the page of a group for a view, with the factor on the error that is visible without it. Shadows have half
// the priority.
void ask(uint view,Entry e,Record r,Joints j) {
    View v=frame.views[view];
    float w,depth,longer=1;
    [branch] if(j.count>0) {
        float3 to=reaches(v,e,r.sphere,j);
        w=abs(.5*(to.x+to.y)); depth=to.x; longer=to.z;
    } else {
        float4 s=sphereOf(instances[e.place.x].world,e.scale.z,float4(r.sphere.xyz,r.sphere.w+asfloat(e.place.w)));
        w=abs(v.vp.apply(float4(s.xyz,1)).w); depth=w-v.depths.w*s.w;
    }
    depth=max(depth,1e-3*w+1e-6);
    float error=min(asfloat(r.rest.x)*longer,1e20)*(view==0 ? e.scale.x : .5*e.scale.y)*v.depths.z/depth;
    counters[frame.asks.x+meshAt(e.place.y).records.w+r.rest.z].max(uint(clamp(error*256.,1.,4e9)));
}

// One cluster of a group: `draw` names its entry and its view and bin.
void test(uint2 draw,uint record,uint number) {
    uint view=draw.y>>16;
    Entry e=entryAt(draw.x);
    Mesh m=meshAt(e.place.y);
    Record r=recordAt(record);
    uint page=pageAt(m.records.w+r.rest.z);
    if(page==NONE) return;
    uint head=page+16*(r.rest.w+number);
    float4 bounds=asfloat(uint4(pool[head],pool[head+1],pool[head+2],pool[head+3]));
    float4 sphere=asfloat(uint4(pool[head+4],pool[head+5],pool[head+6],pool[head+7]));
    uint finer=pool[head+12];
    uint own=pool[head+14],made=pool[head+15];
    // A finer cluster replaces it, if that is resident.
    bool wanted=finer!=NONE && !replaced(view,e,sphere,asfloat(pool[head+8]),jointsAt(e,m,page+(made&0xffffu),made>>16,true));
    if(wanted && pageAt(m.records.w+finer)!=NONE) return;
    Joints follows=jointsAt(e,m,page+(own&0xffffu),own>>16,true);
    bool later;
    if(gone(view,e,bounds,follows,later)) return;
    if(later) {
        uint slot=counters[LATER_CLUSTERS].add(1);
        if(slot<frame.lists.w-frame.lists.z) items[frame.lists.z+slot]=uint4(draw,record,number);
        else full(3);
        return;
    }
    uint slot=counters[DRAWN_TAIL].add(1);
    if(slot>=frame.sizes.z) { full(4); return; }
    if(wanted) counters[LACKED].add(1);
    uint size=pool[head+9],triangles=size&0xffffu,bin=draw.y&0xffffu;
    Drawn d;
    d.place=uint4(e.place.x,page+pool[head+10],head*2654435761u,view|(e.place.z&255u)<<16);
    d.grid=m.grid;
    d.draw=uint4(bin|e.place.z<<31,size,page+pool[head+11],follows.count>0 ? follows.first|(pool[head+13]>>16)<<28 : 0);
    drawn[slot]=d;
    counters[BINS+now[NOW_ROUND]*frame.sizes.x+bin].add(triangles);
}
#endif

#ifdef RECORDS
[numthreads(32,1,1)]
void clusterRecords(uint3 at:SV_GroupID,uint thread:SV_GroupIndex) {
    uint i=at.y*WIDE+at.x;
    if(i>=now[NOW_QUEUE_COUNT]) return;
    uint4 item=items[now[NOW_QUEUE_FROM]+i];
    if(thread>=item.w) return;
    uint view=item.y>>16,number=item.z+thread;
    Entry e=entryAt(item.x);
    Record r=recordAt(number);
    Joints follows=jointsOf(e,meshAt(e.place.y),number);
    if(replaced(view,e,r.sphere,asfloat(r.rest.x),follows)) return;
    bool later;
    if(gone(view,e,r.bounds,follows,later)) return;
    if(later) {
        uint slot=counters[LATER_RECORDS].add(1);
        if(slot<frame.lists.z-frame.lists.y) items[frame.lists.y+slot]=uint4(item.xy,number,1);
        else full(2);
        return;
    }
    if((r.rest.y&GROUP)!=0) {
        uint slot=counters[GROUP_TAIL].add(1);
        if(slot<frame.lists.y-frame.lists.x) items[frame.lists.x+slot]=uint4(item.xy,number,r.rest.y&~GROUP);
        else full(1);
        if(frame.asks.x!=0) ask(view,e,r,follows);
        return;
    }
    uint slot=counters[QUEUE_TAIL].add(1);
    if(slot<frame.lists.x) items[slot]=uint4(item.xy,meshAt(e.place.y).records.x+r.rest.z,r.rest.y);
    else full(0);
}
#endif

#ifdef CLUSTERS_PASS
[numthreads(32,1,1)]
void clusterGroups(uint3 at:SV_GroupID,uint thread:SV_GroupIndex) {
    uint i=at.y*WIDE+at.x;
    if(i>=now[NOW_GROUP_COUNT]) return;
    uint4 item=items[frame.lists.x+now[NOW_GROUP_FROM]+i];
    if(thread<item.w) test(item.xy,item.z,thread);
}
#endif

#ifdef LATER
[numthreads(64,1,1)]
void clusterLater(uint3 at:SV_GroupID,uint thread:SV_GroupIndex) {
    uint i=(at.y*WIDE+at.x)*64+thread;
    if(i>=now[NOW_LATER]) return;
    uint4 item=items[frame.lists.z+i];
    test(item.xy,item.z,item.w);
}
#endif

#if defined(STEP) || defined(PLAN) || defined(BIN) || defined(DRAWS) || defined(AGAIN) || defined(RETRY)
[[vk::binding(5,0)]] RWStructuredBuffer<COUNTER> counters : register(u0);
[[vk::binding(8,0)]] RWStructuredBuffer<uint> args : register(u3);
void groups(uint at,uint count) {
    args[at]=min(count,WIDE);
    args[at+1]=(count+WIDE-1)/WIDE;
    args[at+2]=1;
}
void tell() {
    static const uint shared[7]={QUEUE_FROM,QUEUE_COUNT,GROUP_FROM,GROUP_COUNT,LATER_CLUSTERS,ROUND,COARSER};
    [unroll] for(uint i=0;i<7;++i) args[NOW+i]=counters[shared[i]].load();
    args[NOW_LATER]=min(args[NOW_LATER],frame.lists.w-frame.lists.z);
}
// The records that the last step added.
#ifdef STEP
[numthreads(1,1,1)]
void clusterStep() {
    uint from=counters[QUEUE_NEXT].load(),to=min(counters[QUEUE_TAIL].load(),frame.lists.x);
    counters[QUEUE_FROM].store(from);
    counters[QUEUE_COUNT].store(to-from);
    counters[QUEUE_NEXT].store(to);
    groups(RECORD_ARGS,to-from);
    tell();
}
#endif
// The groups that the records led to.
#ifdef PLAN
[numthreads(1,1,1)]
void clusterPlan() {
    uint from=counters[GROUP_NEXT].load(),to=min(counters[GROUP_TAIL].load(),frame.lists.y-frame.lists.x);
    counters[GROUP_FROM].store(from);
    counters[GROUP_COUNT].store(to-from);
    counters[GROUP_NEXT].store(to);
    groups(GROUP_ARGS,to-from);
    tell();
}
#endif
// The second round starts from what the first found hidden.
#ifdef AGAIN
[numthreads(1,1,1)]
void clusterAgain() {
    counters[ROUND].store(1);
    counters[TRIES].store(0);
    counters[FULL].store(counters[FULL].load()<<8); // The second round clears its own bits when it restarts.
    uint tail=min(counters[QUEUE_TAIL].load(),frame.lists.x),group=min(counters[GROUP_TAIL].load(),frame.lists.y-frame.lists.x);
    counters[QUEUE_TAIL].store(tail);
    counters[GROUP_TAIL].store(group);
    uint shown=min(counters[DRAWN_TAIL].load(),frame.sizes.z);
    counters[DRAWN_FROM].store(shown); counters[DRAWN_TAIL].store(shown);
    uint records=min(counters[LATER_RECORDS].load(),frame.lists.z-frame.lists.y);
    counters[QUEUE_FROM].store(frame.lists.y);
    counters[QUEUE_COUNT].store(records);
    groups(RECORD_ARGS,records);
    groups(LATER_ARGS,(min(counters[LATER_CLUSTERS].load(),frame.lists.w-frame.lists.z)+63)/64);
    tell();
}
#endif
// When a list was too short the round restarts with more error. Otherwise the remaining steps have no work.
#ifdef RETRY
[numthreads(1,1,1)]
void clusterRetry() {
    bool second=counters[ROUND].load()!=0;
    uint first=second ? frame.sizes.x : 0,wanted=0;
    [loop] for(uint i=0;i<frame.sizes.x;++i) wanted+=counters[BINS+first+i].load();
    // The first round of the camera leaves a quarter for its second.
    float keep=frame.screen.w<0 || second ? 1. : .75,over=0,taken=float(counters[TRIANGLES].load());
    float room=keep*float(frame.sizes.y)-taken,aim=keep*float(frame.tree.w)-taken,more=asfloat(counters[COARSER].load());
    over=max(over,float(counters[DRAWN_TAIL].load())/(keep*float(frame.sizes.z)));
    over=max(over,float(counters[QUEUE_TAIL].load())/float(frame.lists.x));
    over=max(over,float(counters[GROUP_TAIL].load())/float(frame.lists.y-frame.lists.x));
    over=max(over,float(counters[LATER_RECORDS].load())/float(frame.lists.z-frame.lists.y));
    over=max(over,float(counters[LATER_CLUSTERS].load())/float(frame.lists.w-frame.lists.z));
    if(over<=1 && float(wanted)<=(more<SPARED ? aim : room)) {
        groups(LATER_ARGS,0);
        groups(RECORD_ARGS,0);
        return;
    }
    // The second round then draws everything again.
    if(second) {
        uint from=counters[DRAWN_FROM].load();
        wanted+=uint(taken);
        over=max(over,float(counters[DRAWN_TAIL].load())/float(max(frame.sizes.z-min(from,frame.sizes.z),1)));
    }
    // Twice the error leaves about half of the triangles, but fewer are removed where even the finest level has little
    // error. Later tries use a larger factor, because one coarser frame is preferable to one with holes. A shadow has a
    // third try only where it requests finer detail than usual. See Lists::tries(). The last try of the picture uses an
    // error that always fits, and no try uses more than that.
    uint tries=counters[TRIES].load();
    // The second round has at least a quarter of the lists. Where the first one left three quarters, its error also
    // fits. Only the triangles and the drawn clusters of both rounds share a list. The others start empty.
    bool left=4*uint(taken)<=frame.sizes.y && 4*counters[DRAWN_FROM].load()<=frame.sizes.z;
    float sure=asfloat(second && !left ? frame.asks.w : frame.asks.z);
    bool last=frame.screen.w<0 ? tries>1 : second || tries!=0;
    float most=max(over,float(wanted)/max(aim,1.)),least=max(over,float(wanted)/max(room,1.));
    float slim=more*1.25*(last ? most*max(most,1.) : most);
    if(slim>SPARED) slim=max(SPARED,more*1.25*(last ? least*max(least,1.) : least));
    slim=max(slim,1.15*more);
    if(sure>0) slim=tries>1 ? sure : min(slim,sure);
    counters[TRIED].store(asuint(slim<LAST ? 0. : more));
    counters[COARSER].store(asuint(slim));
    counters[TRIES].store(tries+1);
    counters[FULL].store(second ? counters[FULL].load()&~255u : 0);
    counters[LACKED].store(0);
    [loop] for(uint k=0;k<frame.sizes.x;++k) counters[BINS+first+k].store(0);
    uint tail=counters[QUEUE_BASE].load(),group=counters[GROUP_BASE].load();
    counters[QUEUE_TAIL].store(tail);
    counters[QUEUE_NEXT].store(second ? tail : 0);
    counters[GROUP_TAIL].store(group);
    counters[GROUP_NEXT].store(group);
    counters[DRAWN_TAIL].store(counters[DRAWN_FROM].load());
    counters[LATER_RECORDS].store(0);
    counters[LATER_CLUSTERS].store(0);
    if(second) {
        // With more error a coarser cluster replaces what was hidden, and the first round left that out. So this starts
        // at the roots again, and for one frame also draws what is drawn already.
        counters[QUEUE_FROM].store(0);
        counters[QUEUE_COUNT].store(tail);
        groups(RECORD_ARGS,tail);
        groups(LATER_ARGS,0);
        tell();
    }
}
#endif
// Assigns every bin its range of the index list, with room for all its triangles, and writes its draw.
#ifdef BIN
[numthreads(1,1,1)]
void clusterBins() {
    uint first=counters[ROUND].load()*frame.sizes.x,next=counters[TRIANGLES].load();
    [loop] for(uint i=0;i<frame.sizes.x;++i) {
        uint count=counters[BINS+first+i].load(),fit=min(count,frame.sizes.y-next);
        if(fit<count) counters[FULL].or(32);
        counters[BINS+first+i].store(next); // Position of its next triangle.
        uint at=DRAW_ARGS+5*(first+i);
        args[at]=0; args[at+1]=1; args[at+2]=3*next; args[at+3]=0; args[at+4]=0;
        next+=fit;
    }
    counters[TRIANGLES].store(next);
    uint from=counters[DRAWN_FROM].load(),to=min(counters[DRAWN_TAIL].load(),frame.sizes.z);
    counters[DRAWN_COUNT].store(to-from);
    groups(INDEX_ARGS,to-from);
    args[NOW_DRAWN_FROM]=from; args[NOW_DRAWN_COUNT]=to-from;
}
#endif
// The draws use the counts of clusterIndices.
#ifdef DRAWS
[numthreads(1,1,1)]
void clusterDraws() {
    uint first=counters[ROUND].load()*frame.sizes.x,shown=0;
    [loop] for(uint i=0;i<frame.sizes.x;++i) {
        uint at=DRAW_ARGS+5*(first+i),from=args[at+2]/3,to=min(counters[BINS+first+i].load(),frame.sizes.y);
        args[at]=3*(max(from,to)-from);
        shown+=max(from,to)-from;
    }
    counters[SHOWN].add(shown);
}
#endif
#endif
#ifdef INDEX
[[vk::binding(1,0)]] StructuredBuffer<Instance> instances : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<uint4> tree : register(t1);
[[vk::binding(3,0)]] StructuredBuffer<uint> pool : register(t2);
[[vk::binding(5,0)]] RWStructuredBuffer<COUNTER> counters : register(u0);
[[vk::binding(7,0)]] StructuredBuffer<Drawn> drawn : register(t5);
[[vk::binding(9,0)]] RWStructuredBuffer<uint> indices : register(u4);
[[vk::binding(12,0)]] StructuredBuffer<uint> now : register(t7);
#define CLUSTER_WORD(i) pool[i]
#define CLUSTER_ROW(i) asfloat(tree[i])
#include "cluster-pose.slang"
static const float FINE=256; // Subpixel precision of the rasterizer, 1/256 pixel.
groupshared float3 corners[128]; // On the screen in those units, y upward, and 1 when the position is valid.
groupshared Atomic<uint> kept[4];
groupshared uint base;
// Whether a triangle may cover a sample. The rasterizer uses its own rounding, so borderline triangles are kept.
bool shows(float3 a,float3 b,float3 c,bool turned,bool both) {
    if(a.z*b.z*c.z==0) return true;
    float2 u=b.xy-a.xy,v=c.xy-a.xy,low=min(a.xy,min(b.xy,c.xy))-1,high=max(a.xy,max(b.xy,c.xy))+1;
    float area=u.x*v.y-u.y*v.x,close=abs(u.x)+abs(u.y)+abs(v.x)+abs(v.y);
    if(!both && (turned ? -area : area)<-close) return false;
    if(any(high<0) || any(low>frame.screen.xy*FINE)) return false;
    return frame.sizes.w>1 || all(ceil(low/FINE-.5)<=floor(high/FINE-.5));
}
// Write the triangles of a cluster that face the view and cover something. An index is the place of the cluster in
// `drawn` and the number of its corner.
[numthreads(128,1,1)]
void clusterIndices(uint3 at:SV_GroupID,uint thread:SV_GroupIndex) {
    uint i=at.y*WIDE+at.x;
    bool used=i<now[NOW_DRAWN_COUNT];
    uint slot=now[NOW_DRAWN_FROM]+(used ? i : 0);
    Drawn d=drawn[slot];
    uint triangles=used ? d.draw.y&0xffffu : 0,bits=d.place.w>>16;
    Instance a=instances[d.place.x];
    bool whole=(bits&WHOLE)!=0 || a.detail.w==2.; // Its shader moves or widens it.
    if(thread<4) kept[thread].store(0);
    if(used && !whole && thread<(d.draw.y>>16)) {
        uint word=d.place.y+7*thread,x=pool[word],y=pool[word+1];
        float3 p=d.grid.xyz+d.grid.w*float3(uint3(x&0x1fffff,(x>>21)|((y&0x3ff)<<11),(y>>10)&0x1fffff));
        [branch] if(d.draw.w!=0) p=posedPoint(cornerPose(d.draw,thread,0),p);
        float4 clip=frame.views[d.place.w&0xffffu].vp.apply(float4(a.world.apply(float4(p,1)).xyz,1));
        float2 on=clip.w>1e-6 ? round((clip.xy/clip.w*.5+.5)*frame.screen.xy*FINE) : 0;
        corners[thread]=float3(on,clip.w>1e-6 && all(abs(on)<16384*FINE) ? 1 : 0);
    }
    GroupMemoryBarrierWithGroupSync();
    uint names=pool[d.draw.z+min(thread,max(triangles,1)-1)];
    bool turned=(d.draw.x>>31)!=0;
    if(thread<triangles && (whole || shows(corners[names&127],corners[(names>>8)&127],corners[(names>>16)&127],turned,(bits&BOTH_SIDES)!=0)))
        kept[thread>>5].or(1u<<(thread&31));
    GroupMemoryBarrierWithGroupSync();
    uint4 mask=uint4(kept[0].load(),kept[1].load(),kept[2].load(),kept[3].load());
    uint4 sums=uint4(countbits(mask.x),countbits(mask.y),countbits(mask.z),countbits(mask.w));
    if(thread==0) {
        uint all=sums.x+sums.y+sums.z+sums.w;
        base=all>0 ? counters[BINS+now[NOW_ROUND]*frame.sizes.x+(d.draw.x&0xffffu)].add(all) : 0;
    }
    GroupMemoryBarrierWithGroupSync();
    uint part=thread>>5,bit=1u<<(thread&31);
    if((mask[part]&bit)==0) return;
    uint to=base+countbits(mask[part]&(bit-1))+(part>0 ? sums.x : 0)+(part>1 ? sums.y : 0)+(part>2 ? sums.z : 0);
    if(to>=frame.sizes.y) return;
    uint name=slot<<7;
    indices[3*to]=name|(names&127);
    indices[3*to+1]=name|((turned ? names>>16 : names>>8)&127);
    indices[3*to+2]=name|((turned ? names>>8 : names>>16)&127);
}
#endif
