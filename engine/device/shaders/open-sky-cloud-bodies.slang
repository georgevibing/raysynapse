// The passes that make the noise and the maps of open-sky-cloud-shape.slang, which explains them.
//   csCloudNoise       a slab of the noise at full size. csCloudNoiseLevel  the next smaller level.
//   csCloudNear, csCloudFar, csCloudHigh   the tiles of a map that are due.
#include "open-sky-cloud-shape.slang"

struct CloudTiles {
    int4 size;        // x: texels along the side of a tile. y: number of tiles. z: first layer or level. w: texels of the map.
    float4 tiles[64]; // xy: first texel. zw: its corner in the air frame.
};
[[vk::binding(9,0)]] ConstantBuffer<CloudTiles> tiles : register(b2);

#if defined(NOISE)
[[vk::binding(30,0)]] [format("rgba8")] WTexture3D<float4> cloudNoiseOut : register(u0);

uint3 noiseDice(int3 p,int around,uint salt) {
    p=((p%around)+around)%around;
    uint3 v=uint3(p)+uint3(salt*131u,salt*7919u,salt*104729u);
    v=v*1664525u+1013904223u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    v^=v>>16u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return v;
}
// Round bumps with sharp creases between them: every cell holds a ball of its own size and the largest wins.
float bumps(float3 p,int around,uint salt) {
    int3 cell=int3(floor(p)); float3 f=p-float3(cell);
    float most=0.;
    [loop] for(int z=-1;z<=1;++z) [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        uint3 v=noiseDice(cell+int3(x,y,z),around,salt);
        float3 r=float3(v>>8u)/16777216.;
        float3 d=float3(x,y,z)+.5+(r-.5)*.9-f;
        float size=lerp(.75,1.15,frac(r.x*97.+r.y*61.));
        most=max(most,size*size-dot(d,d));
    }
    return sqrt(max(0.,most))/1.15;
}
// Three slopes at once, for a swirl.
float3 slopeNoise(float3 p,int around,uint salt,out float3x3 slope) {
    int3 cell=int3(floor(p)); float3 f=p-float3(cell);
    float3 u=f*f*f*(f*(f*6.-15.)+10.), du=30.*f*f*(f*(f-2.)+1.), sum=0.;
    slope=float3x3(0,0,0,0,0,0,0,0,0);
    [loop] for(int i=0;i<8;++i) {
        int3 o=int3(i&1,(i>>1)&1,i>>2);
        float3 r=float3(noiseDice(cell+o,around,salt)>>8u)/16777216.*2.-1.;
        float3 w=lerp(1.-u,u,float3(o)), dw=lerp(-du,du,float3(o));
        float weight=w.x*w.y*w.z;
        sum+=r*weight;
        slope[0]+=r*(dw.x*w.y*w.z); slope[1]+=r*(w.x*dw.y*w.z); slope[2]+=r*(w.x*w.y*dw.z);
    }
    return sum;
}
float3 swirl(float3 p,int around,uint salt) {
    float3x3 s; slopeNoise(p,around,salt,s); // s[axis][component]
    return float3(s[1].z-s[2].y,s[2].x-s[0].z,s[0].y-s[1].x);
}
// Strands: bumps pulled along by a swirl.
float strands(float3 p,int around,uint salt) {
    float3 q=p+.22*swirl(p,around,salt)+.10*swirl(p*2.,around*2,salt+1);
    return bumps(q,around,salt+2);
}
[numthreads(8,8,4)]
void csCloudNoise(uint3 id:SV_DispatchThreadID) {
    uint3 at=id+uint3(0,0,tiles.size.z);
    float3 p=(float3(at)+.5)/tiles.size.w;
    float4 o;
    o.r=(strands(p*4.,4,11)+.5*strands(p*8.,8,21)+.25*strands(p*16.,16,31))/1.75;
    o.g=(strands(p*10.,10,41)+.5*strands(p*20.,20,51))/1.5;
    o.b=(bumps(p*4.,4,61)+.5*bumps(p*8.,8,71)+.25*bumps(p*16.,16,81))/1.75;
    o.a=(bumps(p*10.,10,91)+.5*bumps(p*20.,20,101))/1.5;
    // Spread to the whole range, with a mean of one half in every channel.
    cloudNoiseOut.Store(at,saturate((o-float4(.709,.714,.730,.714))/float4(.48,.59,.46,.58)+.5));
}
#elif defined(NOISE_LEVEL)
[[vk::binding(30,0)]] [format("rgba8")] WTexture3D<float4> cloudNoiseOut : register(u0);
[numthreads(4,4,4)]
void csCloudNoiseLevel(uint3 id:SV_DispatchThreadID) { // The mean of eight. The level below repeats, so nothing is lost at the border.
    float n=float(tiles.size.w);
    cloudNoiseOut.Store(id,cloudNoise.SampleLevel(wrap,(float3(id)+.5)/n,0));
}
#else

// ---- Bodies -------------------------------------------------------------------------------------------------------
struct Puff { float4 head, foot; float soft; }; // Centre in the air frame and radius, above and on the base.
static const int PUFFS=48;
static Puff puffs[PUFFS];
static int puffCount;

float2 cloudCell(int2 cell,float size) { return float2(cell)*size; }
int2 cloudWhole(int2 cell,float size) { return cell+cloud.unit.xy*int(CLOUD_UNIT/size+.5); }

// A smooth field of 0 to 1 with hills `size` apart.
float cloudField(float2 air,float size,uint salt) {
    float2 p=air/size, i=floor(p), f=p-i, u=f*f*(3.-2.*f);
    int2 c=cloudWhole(int2(i),size);
    float4 h=float4(cloudRand(cloudDice(c,salt)).x,cloudRand(cloudDice(c+int2(1,0),salt)).x,cloudRand(cloudDice(c+int2(0,1),salt)).x,cloudRand(cloudDice(c+int2(1,1),salt)).x);
    return lerp(lerp(h.x,h.y,u.x),lerp(h.z,h.w,u.x),u.y);
}
// Bands along a direction that stays, so that the field does not turn when the wind does.
float cloudBands(float2 air,float2 along,float apart,uint salt) {
    float2 p=air+float2(cloud.unit.xy)*CLOUD_UNIT;
    p=float2(dot(p,along)/(6.*apart),dot(p,float2(-along.y,along.x))/apart);
    float2 i=floor(p), f=p-i, u=f*f*(3.-2.*f); int2 c=int2(i);
    float4 h=float4(cloudRand(cloudDice(c,salt)).x,cloudRand(cloudDice(c+int2(1,0),salt)).x,cloudRand(cloudDice(c+int2(0,1),salt)).x,cloudRand(cloudDice(c+int2(1,1),salt)).x);
    return lerp(lerp(h.x,h.y,u.x),lerp(h.z,h.w,u.x),u.y);
}
float cloudStreet(float2 air,float apart,uint salt) {
    return cloud.wind.z*cloudBands(air,cloud.streets.xy,apart,salt)+cloud.wind.w*cloudBands(air,cloud.streets.zw,apart,salt+1u);
}
// How crowded the heaps are here. Its mean over the sky is the share that the state asks for.
float cloudCrowd(float2 air) {
    float c=cloud.heaps.x;
    float g=.6*cloudField(air,12.,40)+.4*cloudField(air,4.8,41);
    c*=lerp(1.,2.*smoothstep(.3,.7,g),cloud.habit.x);
    if(cloud.habit.y>0.) c*=lerp(1.,2.*smoothstep(.3,.7,cloudStreet(air,3.2,42)),cloud.habit.y);
    if(cloud.map.w>0.) c=lerp(c,cloudMap.SampleLevel(smooth,(air+cloud.map.xy)/cloud.map.z,0).x,cloud.map.w);
    return c;
}
// One height for the bases of a whole field, up to 40 m apart over kilometres.
float cloudFloor(float2 air) { return .08*(cloudField(air,3.,50)-.5); }

struct Heap { float2 centre; float radius, high, fall; uint life, since; float part; int2 whole; uint salt; };
// The cloud of a cell, or false. `size` is the width of the cell.
bool cloudHeap(int level,int2 cell,float size,out Heap h) {
    h=(Heap)0;
    int2 whole=cloudWhole(cell,size);
    uint3 v=cloudDice(whole,uint(level));
    uint life=uint((1000.+900.*cloudRand(v).x)*(1.+.35*level)), t=uint(cloud.unit.z)+(v.y>>4u)%life;
    h.life=life; h.since=t%life; h.part=cloud.place.z; h.whole=whole;
    h.salt=16u+uint(level)+(t/life)*64u;
    float age=(float(h.since)+h.part)/float(life);
    float3 a=cloudRand(cloudDice(whole,h.salt));
    h.centre=(float2(cell)+.5+(a.xy-.5)*.8)*size;
    float grown=saturate((cloudCrowd(h.centre)*cloud.sizes[level]-a.z)/.15);
    if(grown<=.01) return false;
    float3 b=cloudRand(cloudDice(whole,h.salt+32u));
    float up=smoothstep(0.,.3,age); h.fall=smoothstep(.62,1.,age);
    float r=size*lerp(.16,.40,b.x*b.x)*sqrt(grown);
    h.high=min(cloud.heaps.z,2.*r*cloud.heaps.w*lerp(.6,1.4,b.y))*lerp(.25,1.,up)*sqrt(grown);
    h.radius=r*lerp(.5,1.,up)*(1.-.4*h.fall)*smoothstep(0.,.06,age)*(1.-smoothstep(.94,1.,age));
    return h.radius>.02;
}
void cloudPuffs(Heap h,int level,float floorHere) {
    float3 b=cloudRand(cloudDice(h.whole,h.salt+33u));
    float turn=b.x*2.*SKY_PI, stretch=lerp(1.,1.6,b.y);
    float2 long=float2(cos(turn),sin(turn));
    int n=5+2*level;
    uint span=h.life/uint(3+level);
    [loop] for(int i=0;i<11;++i) {
        if(i>=n || puffCount>=PUFFS) break;
        float3 c=cloudRand(cloudDice(h.whole,h.salt+1024u*uint(i+1)));
        float out_=sqrt((float(i)+.6*c.x)/float(n)), w=2.39996323*float(i)+1.5*c.y;
        float2 off=float2(cos(w),sin(w))*out_*.8*h.radius;
        off=long*dot(off,long)*(stretch-1.)+off;
        bool core=i<2; // Two that stay for the life of the cloud. The others rise and dissolve in turn.
        float u=core ? .6 : (float((h.since+uint(c.y*float(span)))%span)+h.part)/float(span);
        float lives=core ? 1. : smoothstep(0.,.25,u)*(1.-smoothstep(.75,1.,u));
        float r=h.radius*lerp(.34,.58,c.z)*lerp(1.,.7,out_)*lives;
        if(r<.015) continue;
        float z=h.high*(1.-.6*out_*out_)*lerp(core?.75:.5,1.,c.x)*(1.-(1.-u)*(1.-u));
        Puff p;
        p.foot=float4(h.centre.x+off.x,floorHere-.3*r,h.centre.y+off.y,r*.85);
        p.head=float4(p.foot.xyz,r);
        p.head.y=floorHere+max(z-r,-.25*r);
        p.head.xz+=cloud.wind.xy*cloud.habit.w*max(0.,z-r);
        p.soft=max(h.fall,core?0.:.7*smoothstep(.6,1.,u));
        puffs[puffCount++]=p;
    }
}
static const float CLOUD_CELLS[4]={.6,1.2,2.4,4.8};
// All puffs that come within `margin` of a column.
void cloudGather(float2 air,float margin) {
    puffCount=0;
    if(cloud.heaps.x<=0. && cloud.map.w<=0.) return;
    [loop] for(int level=0;level<4;++level) {
        if(cloud.sizes[level]<=0.) continue;
        float size=CLOUD_CELLS[level]; int2 home=int2(floor(air/size));
        int n=level<2?5:3; // Small cells need two rows of neighbours to cover the margin.
        [loop] for(int k=0;k<25;++k) {
            if(k>=n*n) break;
            Heap h;
            if(!cloudHeap(level,home+int2(k%n,k/n)-n/2,size,h)) continue;
            float2 lean=cloud.wind.xy*cloud.habit.w*h.high, d=air-h.centre;
            float along=saturate(dot(d,lean)/max(1e-6,dot(lean,lean)));
            if(length(d-lean*along)<h.radius*1.9+margin) cloudPuffs(h,level,cloud.heaps.y+cloudFloor(h.centre));
        }
    }
}
float cloudJoin(float a,float b,float k) { float h=max(0.,k-abs(a-b))/k; return min(a,b)-h*h*k*.25; }

// Distance to the heaps, and how far the nearest has dissolved.
float2 cloudHeaps(float3 air) {
    float gap=1e3, soft=0., sum=1e-6;
    [loop] for(int i=0;i<puffCount;++i) {
        Puff p=puffs[i];
        float3 up=p.head.xyz-p.foot.xyz, d=air-p.foot.xyz;
        float t=saturate(dot(d,up)/max(1e-8,dot(up,up)));
        float g=length(d-up*t)-lerp(p.foot.w,p.head.w,t);
        float w=exp(-g/.05); soft+=w*p.soft; sum+=w;
        gap=cloudJoin(gap,g,.06);
    }
    return float2(gap,soft/sum);
}
// The heaps in a column: height of their top, or outside of the widest part of the nearest, distance to their outline
// and how far they have dissolved.
float3 cloudHeapsColumn(float2 air) {
    float high=-1e3, edge=1e3, beside=0., soft=0., sum=1e-9;
    [loop] for(int i=0;i<puffCount;++i) {
        Puff p=puffs[i];
        float2 lean=p.head.xz-p.foot.xz;
        float t=dot(lean,lean)>1e-6 ? saturate(dot(air-p.foot.xz,lean)/dot(lean,lean)) : 1.;
        float r=lerp(p.foot.w,p.head.w,t), d=length(air-p.foot.xz-lean*t), middle=lerp(p.foot.y,p.head.y,t);
        if(d<r) high=-cloudJoin(-high,-(middle+sqrt(r*r-d*d)),.06);
        edge=cloudJoin(edge,d-r,.06);
        float w=exp(clamp((r-d)/.04,-60.,20.)); soft+=w*p.soft; beside+=w*middle; sum+=w;
    }
    return float3(high>-1e2?high:beside/sum,edge,soft/sum);
}

// A layer of cells or rolls: base above that of the state, thickness, below zero the distance to it, and torn edges.
float3 cloudSheet(float2 air) {
    if(cloud.sheet.x<=0.) return float3(0,-1e3,0);
    float2 bent=air+.35*(float2(cloudField(air,1.2,60),cloudField(air,1.2,61))-.5);
    float size=2.4; int2 home=int2(floor(bent/size));
    float first=1e3, second=1e3;
    [loop] for(int k=0;k<9;++k) {
        int2 c=home+int2(k%3-1,k/3-1);
        uint3 v=cloudDice(cloudWhole(c,size),62);
        float3 r=cloudRand(v);
        float turn=2.*SKY_PI*(float((uint(cloud.unit.z)+(v.y>>8u))%5400u)+cloud.place.z)/5400.;
        float2 d=(float2(c)+.5+(r.xy-.5)*.7)*size+.25*float2(cos(turn),sin(turn))-bent;
        float g=length(d);
        if(g<first) { second=first; first=g; } else second=min(second,g);
    }
    float cells=smoothstep(0.,.9,second-first)*(1.-.35*first*first);
    float rolls=cloudStreet(bent,1.6,64);
    float v=lerp(cells,smoothstep(.2,.8,rolls),cloud.sheet.w);
    v=.55*v+.25*cloudField(air,.8,66)+.2*cloudField(air,8.,67);
    float edge=lerp(.95,-.35,cloud.sheet.x), over=v-edge;
    float thick=over>0. ? cloud.sheet.z*min(1.4,sqrt(over*2.2)) : over*1.5;
    float relief=cloud.weave.x*(cloudField(bent,1.2,68)+.5*cloudField(bent,.6,69)-.75);
    return float3(relief-.15*min(thick,.4),thick,.5*smoothstep(.25,0.,over));
}

#if defined(NEAR)
[[vk::binding(30,0)]] [format("rgba8")] WTexture3D<float4> cloudNearOut : register(u0);
[numthreads(8,8,1)]
void csCloudNear(uint3 id:SV_DispatchThreadID) { // One layer of the dispatch is one tile.
    float step=cloud.nearPlace.z/cloud.nearPlace.w;
    float4 tile=tiles.tiles[id.z];
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(cloud.nearPlace.w);
    cloudGather(air,.6);
    float3 sheet=cloudSheet(air);
    float level=log2(max(1.,step/.0125)), alone=cloudHighAt(air).z;
    int layers=int(cloud.nearRise.w);
    [loop] for(int i=0;i<128;++i) {
        if(i>=layers) break;
        float y=cloud.nearRise.x+cloud.nearRise.y*pow((float(i)+.5)/float(layers),cloud.nearRise.z);
        float floorHere=cloud.heaps.y+cloudFloor(air), kind=1.;
        float2 h=cloudHeaps(float3(air.x,y,air.y));
        h.x=-cloudJoin(-h.x,y-floorHere,.04);
        if(sheet.y>-1.) {
            float low=cloud.sheet.y+sheet.x, g=cloudColumn(y,float4(low,low+max(0.,sheet.y),-sheet.y,0));
            if(g<h.x) { kind=0.; h.y=sheet.z; }
            h.x=cloudJoin(h.x,g,.06);
        }
        float body=h.x;
        if(h.x<CLOUD_BILLOW) h.x-=2.*CLOUD_BILLOW*cloud.matter.w*cloudUneven(y-(kind>0.?floorHere:cloud.sheet.y-.2))*cloudBillows(float3(air.x,y,air.y),level);
        // Beyond the puffs of this column nothing is known but what the widest map says.
        float reach=max(alone,min(body,.6)-CLOUD_BILLOW-CLOUD_DETAIL-step);
        cloudNearOut.Store(uint3(at,uint(i)),float4(saturate(.5-h.x/(2.*CLOUD_NEAR)),h.y,kind,floor(255.*saturate(reach*.5))/255.));
    }
}
#endif

float4 cloudFarColumn(float2 air) {
    float low=cloud.heaps.y+cloudFloor(air);
    float3 h=cloudHeapsColumn(air), s=cloudSheet(air);
    float4 o=float4(low,max(low,h.x),h.y,h.z);
    if(-s.y<h.y) { // The sheet is nearer.
        low=cloud.sheet.y+s.x;
        float top=low+max(0.,s.y);
        o=h.y<0. ? float4(min(low,o.x),max(top,o.y),-s.y,s.z) : float4(low,top,-s.y,s.z);
    }
    return o;
}
#if defined(FAR)
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2DArray<float4> cloudFarOut : register(u0);
[numthreads(8,8,1)]
void csCloudFar(uint3 id:SV_DispatchThreadID) {
    float4 place=tiles.size.z>0?cloud.farWide:cloud.farPlace, tile=tiles.tiles[id.z];
    float step=place.z/place.w;
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(place.w);
    cloudGather(air,.6);
    float4 here=cloudFarColumn(air);
    here.z=clamp(here.z,-1.,1.);
    cloudFarOut.Store(uint3(at,uint(tiles.size.z)),here);
}
#endif
#if defined(HIGH)
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> cloudHighOut : register(u0);
[numthreads(8,8,1)]
void csCloudHigh(uint3 id:SV_DispatchThreadID) {
    float4 tile=tiles.tiles[id.z];
    float step=cloud.highPlace.z/cloud.highPlace.w;
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(cloud.highPlace.w);
    float alone=1e3, wet=0.;
    [loop] for(int level=0;level<4;++level) {
        if(cloud.sizes[level]<=0.) continue;
        float size=CLOUD_CELLS[level]; int2 home=int2(floor(air/size));
        alone=min(alone,size*1.1); // Two cells away and farther, less the reach of a cloud.
        [loop] for(int k=0;k<25;++k) {
            Heap h;
            if(!cloudHeap(level,home+int2(k%5-2,k/5-2),size,h)) continue;
            float2 lean=cloud.wind.xy*cloud.habit.w*h.high, d=air-h.centre;
            float away=length(d-lean*saturate(dot(d,lean)/max(1e-6,dot(lean,lean))))-h.radius*1.9;
            alone=min(alone,away);
        }
    }
    float3 sheet=cloudSheet(air);
    if(cloud.sheet.x>0.) alone=min(alone,sheet.y>0.?0.:min(.8,-sheet.y));
    cloudHighOut.Store(at,float4(-2.,sheet.y>0.?0.:1.,max(0.,alone-CLOUD_BILLOW-CLOUD_DETAIL-1.5*step),wet));
}
#endif
#endif
