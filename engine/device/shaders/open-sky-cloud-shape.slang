// The shapes of the clouds of Quality::openSky. Lengths are kilometres, times are seconds.
//
// A cloud is a group of puffs of rising air that share one flat base. Each puff rises, stands and dissolves, and so
// does the cloud. Sheets are a layer with cells or rolls. All of it follows from the state, a seed and the time: the
// CPU gets the same answer from the same whole numbers.
//
// Three maps hold the large shapes, so a march pays the same for any weather. They rest in the moving air:
//   cloudNear  up to three boxes around the camera, each with wider voxels. It holds the distance to the surface, .5
//              on it. A layer has four heights in xyzw and shares the last with the next layer, so one lookup is enough.
//   cloudFar   two squares around the camera, by columns. x: base. y: top, outside that of the nearest cloud.
//              z: distance to the outline. Inside, below zero, how level the top is. w: how far it has dissolved.
//   cloudHigh  the widest square. x: thickness of the anvil of a storm, below zero the distance to it. y: sheet or heap. z: kilometres without any
//              cloud. w: falling water, millimetres an hour.
// The billows and wisps that a march adds come from cloudNoise. x: round bumps. y: strands. Two bytes for each texel:
// reads that miss the cache cost most of a march, and they cost by the byte.
//
// Passes: csCloudNoise and csCloudNoiseLevel once at the start, csCloudNear, csCloudFar and csCloudHigh for some
// tiles in every frame. Bindings 0 to 9 belong to this file.
#ifndef OPEN_SKY_CLOUD_SHAPE
#define OPEN_SKY_CLOUD_SHAPE
#include "open-sky.slang"

struct CloudFrame {
    float4 place;     // xy: add to x and z of the scene to come to the air frame. z: part of a second. w: near boxes, 0 off.
    int4 unit;        // xy: which square of 24 km of the air holds the origin of the air frame. z: whole seconds. w: seed.
    float4 drift;     // xy: how far the air has moved since the last frame, along x and z. z: how far billows have risen, wrapped at 24 km. w: unused.
    float4 eye;       // xy: the camera in the air frame. z: columns along the side of a near box. w: number of near boxes.
    float4 nearRise;  // x: lowest height of the near boxes. y: their height. z: power of the spacing. w: heights, 1 + 3 n.
    Rows<3> near;     // xy: add to the air frame for this box. z: its width. w: the largest distance that it knows.
    float4 farPlace;  // xy: add for the finer far map. z: its width. w: texels along a side.
    float4 farWide;   // The same for the wider one.
    float4 highPlace; // The same for cloudHigh.
    float4 reach;     // xy: no cloud below or above. z: the same for all but storms. w: top of the anvils, 0 for none.
    float4 heaps;     // x: how many there are, not a share. y: base. z: thickness of the tallest. w: height of a cloud over its width.
    float4 habit;     // x: gathering in groups. y: in streets. z: power of the sizes, more small ones above 1. w: sideways lean of a tower.
    float4 sizes;     // Share of the clouds of the four sizes of cell: 0.6, 1.2, 2.4 and 4.8 km.
    float4 sheet;     // x: share of the sky. y: base. z: thickness. w: 0 cells, 1 rolls.
    float4 weave;     // x: relief of the underside. y: how torn the edges are. z: scraps below rain. w: level of the
                      // sheet that leaves the asked share of the sky above it.
    float4 wind;      // xy: unit direction of the wind at the clouds. zw: how much of the two directions of streets.
    float4 streets;   // Two unit directions of streets.
    float4 matter;    // x: extinction of dense cloud. y: height over which it gets dense. z: width of an edge. w: billows.
    float4 rain;      // x: millimetres an hour below the thick clouds. y: extinction of an anvil. z: heaps.x that covers as much as heaps
                      // can. w: how much of the clouds are heaps, for the map.
    float4 map;       // Share of the ground with clouds, from the caller. xy: add to the air frame. z: width. w: how much it counts.
    Rows<8> storms;   // Two for each of four: x and z in the air frame, radius, age 0 to 1; top, length of the anvil, rain, seed.
};
[[vk::binding(1,0)]] ConstantBuffer<CloudFrame> cloud : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(3,0)]] SamplerState wrap : register(s1); // Linear between texels and levels, repeats.
[[vk::binding(4,0)]] Texture3D<float2> cloudNoise : register(t0);
[[vk::binding(5,0)]] Texture2DArray<float4> cloudNear : register(t1);
[[vk::binding(6,0)]] Texture2DArray<float4> cloudFar : register(t2);
[[vk::binding(7,0)]] Texture2D<float4> cloudHigh : register(t3);
[[vk::binding(8,0)]] Texture2D<float4> cloudMap : register(t4);

static const float CLOUD_ANVIL=4.6;  // The most that an anvil and its pouches are thick, kilometres.
static const float CLOUD_UNIT=24.;   // All that repeats in the air frame repeats after half this many kilometres.
static const float CLOUD_BILLOW=.15; // The large billows move the surface by this much at most.
static const float CLOUD_DETAIL=.06; // The detail that a march adds, at most.
static const float CLOUD_FRINGE=.1;  // Nothing is added farther than this from the surface that the maps hold.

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
// Lowest base and highest top of all clouds now, kilometres above the sea.
float2 cloudLevels() { return cloud.reach.xy; }
// How far the air has moved since the last frame, kilometres. The clouds of all heights travel together.
float3 cloudDrift(float height) { return float3(cloud.drift.x,0,cloud.drift.y); }
// Add this to a place to come to the frame that travels with the air. It jumps by whole CLOUD_UNITs, and cloud.unit.xy
// counts them: a map in that frame keeps its texels when a whole number of them fits into CLOUD_UNIT.
float3 cloudAnchor() { return float3(cloud.place.x,0,cloud.place.y); }

// Distance to the surface in one of the near boxes, kilometres, at most the largest that it knows.
// The boxes around the camera have a set of layers each. One more set, only there while there are storms, holds a storm in
// each quarter.
float cloudHeld(float2 at,float y,int set,float most) {
    float up=pow(saturate((y-cloud.nearRise.x)/cloud.nearRise.y),1./cloud.nearRise.z)*(cloud.nearRise.w-1.);
    float layers=(cloud.nearRise.w-1.)/3., layer=min(floor(up/3.),layers-1.), f=up-3.*layer;
    float4 s=cloudNear.SampleLevel(wrap,float3(at,layer+layers*float(set)),0);
    float d=f<1. ? lerp(s.x,s.y,f) : f<2. ? lerp(s.y,s.z,f-1.) : lerp(s.z,s.w,f-2.);
    return (.5-d)*2.*most;
}
float cloudNearAt(float3 air,int box) {
    float4 m=cloud.near[box];
    return cloudHeld((air.xz+m.xy)/m.z,air.y,box,m.w);
}
// The square that holds a storm: its middle in the air frame and its width.
float3 cloudStormPlace(int i) {
    float4 a=cloud.storms[2*i];
    float2 lean=cloud.wind.xy*cloud.habit.w*max(0.,cloud.storms[2*i+1].x-cloud.heaps.y);
    return float3(a.xy+.5*lean,5.2*a.z+length(lean));
}
// Storms that a look can meet, a bit each. A march leaves out what its ray never comes near.
static uint cloudStorms=15u;
// Kilometres to the body of a storm, never too many. Towers and scraps stay within a cone around the axis, which leans with
// the wind: 2.1 of its radii wide at the base and 1.1 at the top for every size, age and wind, and a little more here.
float cloudStormAway(int i,float3 air) {
    float4 a=cloud.storms[2*i]; float up=max(0.,air.y-cloud.heaps.y), slim=1.2*a.z/(cloud.storms[2*i+1].x-cloud.heaps.y), lean=slim+cloud.habit.w;
    float wide=max(2.4*a.z-slim*up,1.2*a.z)+.15;
    return (length(air.xz-a.xy-cloud.wind.xy*cloud.habit.w*up)-wide)/sqrt(1.+lean*lean); // Its side is not upright.
}
// x: distance to what the maps of the storms hold, other clouds in their squares too. At most 1 km inside a square, and the
// way to it outside. y: to the body of a storm alone, which can be longer. `low`: other clouds can be at this height.
float2 cloudStormGap(float3 air,bool low=true) {
    float2 gap=1e3; uint left=cloud.reach.w>0. ? cloudStorms : 0u;
    [loop] for(int n=0;n<4;++n) {
        if(left==0u) break;
        int i=int(firstbitlow(left)); left&=left-1u;
        if(cloud.storms[2*i].z<=0.) continue;
        float body=cloudStormAway(i,air), held;
        [branch] if(body>1. && !low) held=body;
        else {
            float3 place=cloudStormPlace(i);
            float2 at=(air.xz-place.xy)/place.z, out_=max(0.,abs(at)-.49)*place.z;
            float away=length(out_);
            if(away>0.) held=away+.25; // Near zero the billows would make cloud of the border.
            else held=cloudHeld(.5*(at+.5+float2(i&1,i>>1)),air.y,int(cloud.eye.w),1.);
            if(body<=1.) body=held;
        }
        gap=min(gap,float2(held,body));
    }
    return gap;
}
float cloudBeyond(float3 air) { return min(cloudColumn(air.y,cloudFarAt(air.xz)),cloudStormGap(air).x); }
int cloudBox(float2 air,out float next) {
    float away=max(abs(air.x-cloud.eye.x),abs(air.y-cloud.eye.y));
    next=0.;
    if(cloud.place.w<=0.) return 3;
    [loop] for(int i=0;i<3;++i) {
        if(i>=int(cloud.eye.w)) break;
        float half=.5*cloud.near[i].z; // The last sixteenth may still hold what was there before.
        if(away<half*.86) { next=max(smoothstep(.72,.86,away/half),1.-cloud.place.w); return i; }
    }
    return 3;
}
float4 cloudFarAt(float2 air) {
    float2 d=abs(air-cloud.eye.xy);
    bool wide=max(d.x,d.y)>cloud.farPlace.z*.46;
    float4 m=wide?cloud.farWide:cloud.farPlace;
    return cloudFar.SampleLevel(wrap,float3((air+m.xy)/m.z,wide?1.:0.),0);
}
float4 cloudHighAt(float2 air) { return cloudHigh.SampleLevel(wrap,(air+cloud.highPlace.xy)/cloud.highPlace.z,0); }

// Billows travel up with the air, so a top rolls out instead of passing through a noise that stands still.
float cloudRisen(float y) { return y-cloud.drift.z; }
// Creases between billows are shallow. Where three of them meet they would be pores.
float cloudCrease(float v,float flat=3.) { return v<0. ? v/(1.-flat*v) : v; }
// The large billows, 400, 200 and 100 m across. They grow with the height above the base.
// The level of the noise with texels of about `width`, for finest texels of `texel` kilometres. A whole level, not a mix of
// two: these reads miss the cache of the card, and they were most of the cost of a march.
float cloudLevel(float width,float texel) { return floor(max(0.,log2(width/texel))+.5); }
float2 cloudBillows(float3 air,float width) { return cloudNoise.SampleLevel(wrap,float3(air.xz,cloudRisen(air.y))/1.6,cloudLevel(width,.0125)); }
// Tall clouds are rougher toward their tops. The maps are too coarse for that, so the place where they are read moves by
// up to half this many kilometres.
float cloudPushes(float y) { return .1*cloud.matter.w*smoothstep(.3,3.5,y-cloud.heaps.y); }
// Where to: waves of 800 and 400 m that repeat after CLOUD_UNIT. Steeper ones would fold the surface into pits.
float3 cloudWaves(float3 air) {
    float3 p=6.2831853/CLOUD_UNIT*float3(air.x,cloudRisen(air.y),air.z);
    float3 a=sin(float3(27.*p.x+11.*p.y-9.*p.z,25.*p.y+13.*p.z+7.*p.x,29.*p.z-10.*p.x+8.*p.y));
    return .35*a*float3(1.,.6,1.)+.1*sin(float3(55.*p.y-19.*p.x,53.*p.z+21.*p.y,57.*p.x-17.*p.z)+a.yzx);
}
// A base is flat: the air condenses at one height. Billows begin above it.
// `inner`: 0 at the rim of a cloud, which is as rough at its base as above, and 1 under its body. `least`: what is
// left of the billows there.
float cloudUneven(float up,float inner,float least) { return lerp(1.,least,inner*(1.-smoothstep(.02,.14,up))); }

// Distance to the clouds from a column of the far map.
float cloudColumn(float y,float4 f) {
    if(f.z>0.) return length(float2(f.z,max(0.,max(y-f.y,f.x-y))));
    return max((y-f.y)*clamp(sqrt(-6.*f.z),.2,1.),f.x-y);
}
// Distance to the anvil of a storm. Pouches hang from its underside.
float cloudAnvil(float3 air,float thick) {
    if(cloud.reach.w<=0.) return 1e3;
    if(thick<=0.) return length(float2(thick,max(0.,air.y-cloud.reach.w)));
    float bottom=cloud.reach.w-thick;
    if(abs(air.y-bottom)<.6) { // Pouches below, in lines along the wind.
        float2 along=float2(dot(air.xz,cloud.wind.xy)/8.4,dot(air.xz,float2(-cloud.wind.y,cloud.wind.x))/3.6);
        bottom-=.6*saturate(thick-.3)*cloudNoise.SampleLevel(wrap,float3(along,air.y/3.2),1.).r;
    }
    return max(air.y-cloud.reach.w,bottom-air.y);
}
// Distance to the surface with the largest lobes only, below zero inside.
float cloudGap(float3 air) {
    float next; int box=cloudBox(air.xz,next);
    if(box>2) return cloudBeyond(air);
    float gap=cloudNearAt(air,box);
    if(next>0.) {
        float other=box+1<int(cloud.eye.w) ? cloudNearAt(air,box+1) : cloudBeyond(air);
        gap=lerp(gap,min(other,cloud.near[box].w),next);
    }
    return gap;
}

// The body of a storm, by its place alone. x: 1 there, 0 away from it. y: 1 on the side where the wind goes. There it
// dissolves, while new towers grow on the other one.
float2 cloudStormy(float3 air) {
    float2 o=0;
    if(cloud.reach.w<=0.) return o;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i];
        if(a.z<=0.) continue;
        float2 d=(air.xz-a.xy-cloud.wind.xy*cloud.habit.w*max(0.,air.y-cloud.heaps.y))/a.z;
        float here=1.-smoothstep(2.,2.6,length(d));
        if(here>o.x) o=float2(here,smoothstep(.2,1.2,dot(d,cloud.wind.xy)));
    }
    return o;
}
// Patches of some kilometres where a storm is calm, 0, or boils, 1.
float cloudBoils(float3 air) {
    float3 p=6.2831853/CLOUD_UNIT*float3(air.x,cloudRisen(air.y),air.z);
    return smoothstep(-.5,.6,sin(8.*p.x+5.*p.y-6.*p.z+1.5*sin(7.*p.z-4.*p.x+6.*p.y)));
}
// Where a ray can meet clouds, worked out once for all of its looks. Lengths are kilometres along it.
struct CloudWay {
    float2 low; // Between the lowest base and the top of the tallest heap or sheet.
    float2 ice; // Where anvils hang.
};
// What one look at the maps says about a place `s` kilometres along such a ray.
struct CloudNearby {
    float gap;   // To the surface with its largest lobes, below zero inside. As cloudGap, with the push of tall clouds.
    float reach; // Kilometres around the place that surely hold no cloud. Counts all detail. 0 where the gap says more.
    float push;  // cloudPushes there.
};
// `free`: ask for the reach too. It comes from wider maps, so only where the finest one says that nothing is near.
CloudNearby cloudNearby(float3 air,float s,CloudWay way,bool free) {
    CloudNearby o; float next; int box=cloudBox(air.xz,next);
    bool low=s>=way.low.x && s<way.low.y; float3 still=air;
    o.push=cloudPushes(air.y); o.reach=0.;
    if(o.push>.01) air+=o.push*cloudWaves(air);
    float way_=1e3; // Kilometres to what is not a storm.
    [branch] if(box<3) {
        o.gap=cloudNearAt(air,box);
        [branch] if(next>0.) {
            float other=box+1<int(cloud.eye.w) ? cloudNearAt(air,box+1) : cloudBeyond(air);
            o.gap=lerp(o.gap,min(other,cloud.near[box].w),next);
        }
        free=free && o.gap>=.9*cloud.near[0].w;
        // The top of a sheet falls steeply at its edge.
        [branch] if(free && low) {
            int wide=int(cloud.eye.w)-1; float gap=wide>box ? cloudNearAt(still,wide) : o.gap-o.push;
            way_=gap*(cloud.sheet.x>0. ? .75 : .9)-.5*cloud.near[wide].z/cloud.eye.z;
        }
    } else {
        float4 f=cloudFarAt(air.xz);
        o.gap=cloudColumn(air.y,f);
        // Above a base only the way to the next outline is sure: a tower may stand beside it. A heap beside a sheet has
        // the lower base.
        float base=cloud.heaps.x>0. ? min(f.x,cloud.heaps.y-.04) : f.x;
        if(low) way_=length(float2(max(0.,f.z-cloud.farWide.z/cloud.farWide.w),max(0.,.9*(base-air.y))));
    }
    [branch] if(cloudStorms!=0u && (box>2 || (free && !low))) {
        float2 storm=cloudStormGap(air,low);
        o.gap=min(o.gap,storm.x); way_=min(way_,.9*storm.y-.1);
    }
    [branch] if(free) {
        // The form of a storm stands out farther.
        float4 high=cloudHighAt(air.xz);
        o.reach=way_-CLOUD_FRINGE-o.push-(cloud.sheet.x>0. ? .03 : 0.)-(cloudStorms!=0u ? .3*cloudStormy(air).x : 0.);
        if(s<way.low.x) o.reach=min(o.reach,way.low.x-s);
        o.reach=max(o.reach,high.z);
        // The distance in the map of the high air does not know anvils, so they come last.
        if(s<way.ice.x) o.reach=min(o.reach,way.ice.x-s); else if(s<way.ice.y) o.reach=min(o.reach,-high.x-.8);
        if(o.gap<.3 && box>2 || box<3 && o.reach<.8*o.gap) o.reach=0.; // Close to a cloud the gap is better.
    }
    return o;
}

float cloudDense(float up,float soft) {
    return cloud.matter.x*lerp(1.,.3,smoothstep(.45,1.,soft))*(.35+.65*pow(min(up/cloud.matter.y,10.),2./3.));
}
struct CloudSeen {
    float loss; // Extinction per kilometre.
    float gap;  // Kilometres to the surface with its detail, below zero inside.
    float fold; // 0 in a crease between billows, 1 on top of one.
};
// Billows and wisps on a surface at the distance `gap`, see CloudNearby. `width`: size of a pixel or a step there. Detail
// finer than that is left out without changing the size of the cloud.
CloudSeen cloudDetailed(float3 air,float gap,float push,float width) {
    CloudSeen o; o.loss=0.; o.gap=gap; o.fold=.5;
    float2 stormy=0; [branch] if(cloudStorms!=0u) stormy=cloudStormy(air); // A storm is a hundred times as large as a heap, so its skin has another scale.
    float vast=saturate(2.*stormy.x-1.), slight=saturate(1.-2.*stormy.x), form=0., crest=1.;
    if(gap>CLOUD_FRINGE+.2*vast) return o;
    float4 column=cloudFarAt(air.xz); float kind=cloudHighAt(air.xz).y;
    float up=max(0.,air.y-column.x), rise=cloudRisen(air.y), soft=column.w, inner=smoothstep(0.,.05,-column.z), uneven=cloudUneven(up,inner,lerp(.35,.1,kind))*cloud.matter.w; // A layer has lumps below.
    // Billows on billows: the small ones stand on the large ones and hardly in the creases between them. Less of all
    // away from the body, or bits would float beside it.
    float2 rough=cloudBillows(air,width);
    float large=cloudCrease(rough.r-.5), curl=rough.g;
    [branch] if(vast>0.) { // Billows of 700 to 200 m carry the form. Heads of 400 to 100 m stand on them everywhere, the largest on their
        // crests and where it boils. In the shade only the creases between heads show that there is a cloud.
        form=cloudCrease(cloudNoise.SampleLevel(wrap,float3(air.xz,rise)/(CLOUD_UNIT/9.),cloudLevel(width,.0208)).r-.5,9.);
        gap-=.75*vast*cloud.matter.w*smoothstep(0.,.3,up)*saturate(1.-gap/.4)*form;
        crest=lerp(1.,1.3*lerp(.65,1.,saturate(.5+2.5*form))*lerp(.75,1.,cloudBoils(air)),vast); large=lerp(large,cloudCrease(rough.r-.5,1.5),vast);
    }
    o.gap=gap;
    if(gap>CLOUD_FRINGE) return o;
    gap-=(2.*CLOUD_BILLOW*cloudUneven(up,inner,lerp(.8,.4,kind))*cloud.matter.w+1.2*push)*crest*saturate(1.-gap/CLOUD_FRINGE)*large;
    o.gap=gap; o.fold=saturate(.5+2.*form+.8*large*crest);
    [branch] if(gap<CLOUD_DETAIL && vast<=0.) {
        // Turned against the maps and against each other, and still repeating after CLOUD_UNIT.
        float3 q=float3(.6*air.x-.8*air.z,.8*air.x+.6*air.z,rise);
        float2 n=cloudNoise.SampleLevel(wrap,q/(4.8/13.),cloudLevel(width,.0029));
        float lump=cloudCrease(n.r-.5), crowd=saturate(1.+2.2*large);
        curl=n.g;
        [branch] if(width<.012) {
            float3 s=float3(5.*air.x+12.*air.z,5.*air.z-12.*air.x,13.*rise)/13.;
            float2 m=cloudNoise.SampleLevel(wrap,s/(24./13./20.),cloudLevel(width,.00072));
            float k=1.-smoothstep(.006,.012,width);
            lump+=.9*k*cloudCrease(m.r-.5)*saturate(1.+2.*lump); curl+=.4*k*(m.g-.5);
        }
        o.gap-=2.*CLOUD_DETAIL*uneven*(cloud.reach.w>0. ? slight : 1.)*saturate(1.-gap/.05)*crowd*lump;
        o.fold=saturate(o.fold+crowd*lump);
    }
    // Where a cloud grows, at its top, the edge is a surface. Its sides thin out in strands over some tens of metres.
    // Where it dissolves, and a little at its base, wisps reach far in, and each of them has an edge of its own.
    soft=lerp(soft,.6*stormy.y,vast);
    float torn=saturate(1.3*soft+.35*(1.-smoothstep(0.,.08,up))*inner);
    float grows=lerp(smoothstep(.45,.8,up/max(.1,column.y-column.x))*(1.-smoothstep(.1,.5,soft)),1.-stormy.y,vast), thins=.08*(1.-grows)*smoothstep(0.,.06,air.y-column.x);
    float shed=soft*kind; // Layers shed no shreds.
    float reaches=.14*(lerp(.25,.5,shed)-curl*lerp(.95,1.35,shed)); // How far outside wisps begin.
    float thin=saturate((reaches-gap)/(.14*.3));
    o.gap-=thins*(.3-curl); // Mostly inward, so a cloud keeps its size.
    float dense=saturate(-o.gap/(cloud.matter.z+width+thins));
    o.gap=lerp(o.gap,min(o.gap,gap-reaches),torn); // The march goes by it, so it is the way to the first thin cloud.
    o.loss=cloudDense(up,soft)*lerp(dense,thin,torn);
    return o;
}
// The ice of an anvil, over what is known of a place already.
void cloudIce(float3 air,float width,inout CloudSeen o) {
    float thick=cloudHighAt(air.xz).x, anvil=cloudAnvil(air,thick);
    o.gap=min(o.gap,anvil); // A ray outside must know of it, or it jumps across the thin end.
    [branch] if(anvil<0.) { // Thin, smooth, drawn out along the wind.
        float2 along=float2(dot(air.xz,cloud.wind.xy)/9.+.35*(air.y-cloud.reach.w),dot(air.xz,float2(-cloud.wind.y,cloud.wind.x))/1.6);
        float fibre=cloudNoise.SampleLevel(wrap,float3(along,air.y/2.4),cloudLevel(width,.0125)).g;
        o.loss=max(o.loss,cloud.rain.y*smoothstep(0.,.9,thick)*saturate(-anvil/.35)*lerp(1.,saturate(2.*fibre-.2),.85*saturate(1.6-thick)));
    }
}

// Extinction without detail, for the maps of light and shadow. The mean is that of cloudAt with a width of 100 m.
// `clear`: kilometres around the place without any, for callers who can leave out looks.
// A beam finds gaps between billows that the mean closes, so in the map of shade a heap ends farther inside. Then as much
// of the light of the sun reaches the land as along rays through all detail. A layer keeps its whole thickness.
#ifdef SHADOW
float cloudEdge() { return lerp(.069,.014,cloud.rain.w); }
#else
float cloudEdge() { return .069; }
#endif
float cloudCoarse(float3 p,out float clear) {
    clear=0.;
    if(p.y<cloud.reach.x || p.y>cloud.reach.y) return 0.;
    float3 air=p+cloudAnchor();
    float2 stormy=cloudStormy(air); float vast=saturate(2.*stormy.x-1.);
    float gap=cloudGap(air)-.04*vast, edge=cloudEdge(), ice=0.; // The billows of a storm make it larger.
    if(cloud.reach.w>0. && air.y>cloud.reach.w-CLOUD_ANVIL) { float thick=cloudHighAt(air.xz).x; ice=lerp(.75,1.,smoothstep(.7,1.6,thick))*cloud.rain.y*smoothstep(0.,.9,thick)*saturate(-cloudAnvil(air,thick)/.35); }
    if(gap>edge) { if(cloud.reach.w<=0. || air.y<cloud.reach.w-CLOUD_ANVIL-1.) clear=min(gap-edge,.95); return ice; }
    float4 column=cloudFarAt(air.xz);
    return max(ice,cloudDense(max(0.,air.y-column.x),lerp(column.w,.6*stormy.y,vast))*saturate((edge-gap)/.2));
}
float cloudCoarse(float3 p) { float clear; return cloudCoarse(p,clear); }
// Falling water at a place of the scene, millimetres an hour, and the height of the base above it.
float cloudRain(float2 place) { return cloudHighAt(place+cloud.place.xy).w; }
float cloudBase(float2 place) { return cloudFarAt(place+cloud.place.xy).x; }
#endif
