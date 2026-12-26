// The shapes of the clouds of Quality::openSky. Lengths are kilometres, times are seconds.
//
// A cloud is a group of puffs of rising air that share one flat base. Each puff rises, stands and dissolves, and so
// does the cloud. Sheets are a layer with cells or rolls. All of it follows from the state, a seed and the time: the
// CPU gets the same answer from the same whole numbers.
//
// Three maps hold the large shapes, so a march pays the same for any weather. They rest in the moving air:
//   cloudNear  a box around the camera. x: distance to the surface, .5 on it. y: how far it has dissolved.
//              z: 0 a sheet, 1 a heap. w: kilometres without any cloud.
//   cloudFar   two squares around the camera, by columns. x: base. y: top, outside that of the nearest cloud.
//              z: distance to the outline, below zero inside. w: how far it has dissolved.
//   cloudHigh  the widest square. x: thickness of the anvil of a storm. y: sheet or heap. z: kilometres without any
//              cloud. w: falling water, millimetres an hour.
// The billows and wisps that a march adds come from cloudNoise.
//
// Passes: csCloudNoise and csCloudNoiseLevel once at the start, csCloudNear, csCloudFar and csCloudHigh for some
// tiles in every frame. Bindings 0 to 9 belong to this file.
#ifndef OPEN_SKY_CLOUD_SHAPE
#define OPEN_SKY_CLOUD_SHAPE
#include "open-sky.slang"

struct CloudFrame {
    float4 place;     // xy: add to x and z of the scene to come to the air frame. z: part of a second. w: near map, 0 off.
    int4 unit;        // xy: which square of 24 km of the air holds the origin of the air frame. z: whole seconds. w: seed.
    float4 drift;     // xy: how far the air has moved since the last frame, along x and z. zw: unused.
    float4 eye;       // xy: the camera in the air frame. zw: between these distances the far maps take over.
    float4 nearPlace; // xy: add to the air frame for the near map. z: its width. w: its columns along a side.
    float4 nearRise;  // x: lowest height of the near map. y: its height. z: power of the spacing. w: number of layers.
    float4 farPlace;  // xy: add for the finer far map. z: its width. w: texels along a side.
    float4 farWide;   // The same for the wider one.
    float4 highPlace; // The same for cloudHigh.
    float4 reach;     // xy: no cloud below or above. z: ceiling without anvils. w: height of the anvils, 0 for none.
    float4 heaps;     // x: share of the sky. y: base. z: thickness of the tallest. w: height of a cloud over its width.
    float4 habit;     // x: gathering in groups. y: in streets. z: pace of their lives. w: sideways lean of a tower.
    float4 sizes;     // Share of the clouds of the four sizes of cell: 0.6, 1.2, 2.4 and 4.8 km.
    float4 sheet;     // x: share of the sky. y: base. z: thickness. w: 0 cells, 1 rolls.
    float4 weave;     // x: relief of the underside. y: how torn the edges are. z: scraps below rain. w: unused.
    float4 wind;      // xy: unit direction of the wind at the clouds. zw: how much of the two directions of streets.
    float4 streets;   // Two unit directions of streets.
    float4 matter;    // x: extinction of dense cloud. y: height over which it gets dense. z: width of an edge. w: billows.
    float4 rain;      // x: millimetres an hour where it rains. y: share of the clouds that rain. zw: unused.
    float4 map;       // Coverage map of the caller. xy: add to the air frame. z: its width. w: how much it counts.
    float4 storms[16];// Two for each of eight: x and z in the air frame, radius, age 0 to 1; top, length of the anvil, rain, seed.
};
[[vk::binding(1,0)]] ConstantBuffer<CloudFrame> cloud : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(3,0)]] SamplerState wrap : register(s1); // Linear between texels and levels, repeats.
[[vk::binding(4,0)]] Texture3D<float4> cloudNoise : register(t0);
[[vk::binding(5,0)]] Texture3D<float4> cloudNear : register(t1);
[[vk::binding(6,0)]] Texture2DArray<float4> cloudFar : register(t2);
[[vk::binding(7,0)]] Texture2D<float4> cloudHigh : register(t3);
[[vk::binding(8,0)]] Texture2D<float4> cloudMap : register(t4);

static const float CLOUD_UNIT=24.;   // All that repeats in the air frame repeats after this many kilometres.
static const float CLOUD_NEAR=.25;   // The near map knows distances up to this.
static const float CLOUD_BILLOW=.11; // The large billows move the surface by this much at most.
static const float CLOUD_DETAIL=.05; // The detail that a march adds, at most.

// Whole numbers in, whole numbers out: the same on every graphics card and on the CPU.
uint3 cloudDice(int2 cell,uint salt) {
    uint3 v=uint3(asuint(cell.x),asuint(cell.y),salt*747796405u+asuint(cloud.unit.w));
    v=v*1664525u+1013904223u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    v^=v>>16u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return v;
}
float3 cloudRand(uint3 v) { return float3(v>>8u)/16777216.; }

// ---- What a march reads -------------------------------------------------------------------------------------------
// Places are kilometres: x and z of the scene, y the height above the sea, with the curve of the earth taken out.
struct CloudHere {
    float loss;    // Extinction per kilometre.
    float inside;  // 0 at the edge, 1 deep in.
    float kind;    // 0 a sheet, 1 a heap.
    float rain;    // Water that falls below this place, millimetres an hour.
};
struct CloudBody { float gap, soft, kind, base; }; // Kilometres to the surface, below zero inside.

// Lowest base and highest top of all clouds now, kilometres above the sea.
float2 cloudLevels() { return cloud.reach.xy; }
// How far the air has moved since the last frame, kilometres. The clouds of all heights travel together.
float3 cloudDrift(float height) { return float3(cloud.drift.x,0,cloud.drift.y); }
// Add this to a place to come to the frame that travels with the air. It jumps by whole CLOUD_UNITs, and cloud.unit.xy
// counts them: a map in that frame keeps its texels when a whole number of them fits into CLOUD_UNIT.
float3 cloudAnchor() { return float3(cloud.place.x,0,cloud.place.y); }

float cloudNearShare(float2 air) {
    return cloud.place.w*(1.-smoothstep(cloud.eye.z,cloud.eye.w,max(abs(air.x-cloud.eye.x),abs(air.y-cloud.eye.y))));
}
float4 cloudNearAt(float3 air) {
    float up=pow(saturate((air.y-cloud.nearRise.x)/cloud.nearRise.y),1./cloud.nearRise.z), edge=.5/cloud.nearRise.w;
    return cloudNear.SampleLevel(wrap,float3((air.xz+cloud.nearPlace.xy)/cloud.nearPlace.z,clamp(up,edge,1.-edge)),0);
}
float4 cloudFarAt(float2 air) {
    float2 d=abs(air-cloud.eye.xy);
    bool wide=max(d.x,d.y)>cloud.farPlace.z*.46;
    float4 m=wide?cloud.farWide:cloud.farPlace;
    return cloudFar.SampleLevel(wrap,float3((air+m.xy)/m.z,wide?1.:0.),0);
}
float4 cloudHighAt(float2 air) { return cloudHigh.SampleLevel(wrap,(air+cloud.highPlace.xy)/cloud.highPlace.z,0); }

// The large billows, 400, 200 and 100 m across. They grow with the height above the base.
float cloudBillows(float3 air,float level) { return cloudNoise.SampleLevel(wrap,air.xzy/1.6,level).b-.5; }
float cloudUneven(float up) { return lerp(.35,1.,smoothstep(0.,.35,up)); }

// Distance to the clouds from a column of the far map. The slope of a dome follows from the distance to its outline.
float cloudColumn(float y,float4 f) {
    if(f.z>0.) return length(float2(f.z,max(0.,max(y-f.y,f.x-y))));
    return max(max((y-f.y)*clamp(sqrt(-6.*f.z),.3,1.),f.x-y),f.z);
}
CloudBody cloudBody(float3 air,float width) {
    CloudBody b;
    b.base=cloud.heaps.y;
    float share=cloudNearShare(air.xz);
    float3 near=float3(CLOUD_NEAR,0,1), far=near;
    if(share>0.) { float4 n=cloudNearAt(air); near=float3((.5-n.x)*2.*CLOUD_NEAR,n.yz); }
    if(share<1.) {
        float4 f=cloudFarAt(air.xz);
        float gap=cloudColumn(air.y,f);
        if(gap<CLOUD_BILLOW) gap-=2.*CLOUD_BILLOW*cloud.matter.w*cloudUneven(air.y-f.x)*cloudBillows(air,max(0.,log2(width/.0125)));
        far=float3(gap,f.w,1);
        b.base=f.x;
        if(cloud.reach.w>0. || cloud.sheet.x>0.) {
            float4 h=cloudHighAt(air.xz);
            far.z=h.y;
            float anvil=abs(air.y-cloud.reach.w+.5*h.x)-.5*h.x;
            if(cloud.reach.w>0. && anvil<far.x) far.xy=float2(anvil,.8);
        }
    }
    float3 mixed=lerp(far,near,share);
    b.gap=mixed.x; b.soft=mixed.y; b.kind=mixed.z;
    return b;
}

// Kilometres around a place that surely hold no cloud. 0 near or in one. Counts all detail.
float cloudReach(float3 p) {
    float3 air=p+cloudAnchor();
    float r=max(max(cloud.reach.x-air.y,air.y-cloud.reach.y),cloudHighAt(air.xz).z), share=cloudNearShare(air.xz);
    if(share>=1.) r=max(r,cloudNearAt(air).w*2.-.01);
    else if(share<=0. && (cloud.reach.w<=0. || air.y<cloud.reach.z)) {
        float4 f=cloudFarAt(air.xz); // Beside a tower the map knows only its own column, so keep steps short there.
        r=max(r,min(cloudColumn(air.y,f),f.z<0.?.3:1e3)-CLOUD_BILLOW-CLOUD_DETAIL-.05);
    }
    return max(0.,r);
}

float cloudDense(CloudBody b,float up) {
    return cloud.matter.x*lerp(1.,.25,b.soft)*lerp(.3,1.,pow(saturate(up/cloud.matter.y),2./3.));
}
// `width`: size of a pixel or a step there. Detail finer than that is left out without changing the size of the cloud.
CloudHere cloudAt(float3 p,float width) {
    CloudHere o; o.loss=0; o.inside=0; o.kind=1; o.rain=0;
    if(p.y<cloud.reach.x || p.y>cloud.reach.y) return o;
    float3 air=p+cloudAnchor();
    CloudBody b=cloudBody(air,width);
    o.kind=b.kind;
    if(b.gap>CLOUD_DETAIL) return o;
    float up=max(0.,air.y-b.base);
    // Turned against the maps and against each other, and still repeating after CLOUD_UNIT.
    float3 q=float3(.6*air.x-.8*air.z,.8*air.x+.6*air.z,air.y);
    float4 n=cloudNoise.SampleLevel(wrap,q/(4.8/13.),max(0.,log2(width/.0029)));
    float lump=n.b-.5, curl=n.r;
    if(width<.012) {
        float3 s=float3(5.*air.x+12.*air.z,5.*air.z-12.*air.x,13.*air.y)/13.;
        float4 m=cloudNoise.SampleLevel(wrap,s/(24./13./20.),max(0.,log2(width/.00072)));
        float k=.3*(1.-smoothstep(.006,.012,width));
        lump+=k*(m.b-.5); curl+=k*(m.r-.5);
    }
    float torn=saturate(b.soft+.5*(1.-smoothstep(0.,.12,up)));
    float dense=saturate((1.5*CLOUD_DETAIL*cloud.matter.w*lump-b.gap)/(cloud.matter.z+width));
    float body=saturate(.2-b.gap/.16), thin=saturate((body-curl*.9)/(1.001-curl*.9));
    o.inside=saturate(-b.gap/CLOUD_NEAR);
    o.loss=cloudDense(b,up)*lerp(dense,thin,torn);
    o.rain=cloudHighAt(air.xz).w;
    return o;
}
// Extinction without detail, for the maps of light and shadow. The mean is that of cloudAt with a width of 100 m.
float cloudCoarse(float3 p) {
    if(p.y<cloud.reach.x || p.y>cloud.reach.y) return 0.;
    float3 air=p+cloudAnchor();
    CloudBody b=cloudBody(air,.05);
    return cloudDense(b,max(0.,air.y-b.base))*saturate(.35-b.gap/.08);
}
// Falling water at a place of the scene, millimetres an hour, and the height of the base above it.
float cloudRain(float2 place) { return cloudHighAt(place+cloud.place.xy).w; }
float cloudBase(float2 place) { return cloudFarAt(place+cloud.place.xy).x; }
#endif
