// Passes that make the noise and the maps described in open-sky-cloud-shape.slang.
//   csCloudNoise       a slab of the noise at full size. csCloudNoiseLevel  the next smaller level.
//   csCloudNear, csCloudFar, csCloudHigh   the tiles of a map that are due.
#include "open-sky-cloud-shape.slang"

#define STORM_RIDERS 14
#define STORM_CELL .75
#define STORM_GULLY .08
#define STORM_BLEND .04
#define STORM_CREASE .035
struct CloudTiles {
    int4 size;        // x: texels along the side of a tile. y: number of tiles. z: first layer or level. w: texels of the map.
    Rows<15> tiles;   // xy: first texel. zw: its corner in the air frame.
};
[[vk::binding(9,0)]] ConstantBuffer<CloudTiles> tiles : register(b2);

#if defined(NOISE) || defined(NOISE_LEVEL)
// Two-byte formats are not storage textures on every device, so the noise goes into a buffer with rows of 256 bytes and
// is copied from there. An element holds four adjacent texels.
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> cloudNoiseOut : register(u0);
void noiseStore(uint3 id,float2 v[4]) {
    uint4 t=uint4(0);
    [unroll] for(int i=0;i<4;++i) { uint2 b=uint2(saturate(v[i])*255.+.5); t[i]=b.x|b.y<<8u; }
    cloudNoiseOut[id.x+32u*(id.y+uint(tiles.size.w)*id.z)]=uint2(t.x|t.y<<16u,t.z|t.w<<16u);
}
#endif
#if defined(NOISE)
uint3 noiseDice(int3 p,int around,uint salt) {
    p=((p%around)+around)%around;
    uint3 v=uint3(p)+uint3(salt*131u,salt*7919u,salt*104729u);
    v=v*1664525u+1013904223u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    v^=v>>16u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return v;
}
// Round bumps with creases between them: every cell holds a sphere of its own radius and the largest value wins. The
// width of the creases varies.
float bumps(float3 p,int around,uint salt) {
    int3 cell=int3(floor(p)); float3 f=p-float3(cell);
    float3 way=2.*SKY_PI*p/float(around);
    float k=lerp(.03,.16,.5+.5*sin(way.x+1.7*sin(way.y+float(salt)))*sin(way.z+1.3*sin(way.x))), sum=0.;
    [loop] for(int z=-1;z<=1;++z) [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        uint3 v=noiseDice(cell+int3(x,y,z),around,salt);
        float3 r=float3(v>>8u)/16777216.;
        float3 d=float3(x,y,z)+.5+(r-.5)*.9-f;
        // r has a 24-bit denominator. Keep all its fractional bits in frac(97*x + 61*y)
        // so contraction cannot change the radius, then the stored byte of a noise texel.
        uint radius=((v.x>>8u)*97u+(v.y>>8u)*61u)&0xffffffu;
        float size=lerp(.75,1.15,float(radius)/16777216.);
        sum+=exp((size*size-dot(d,d))/k);
    }
    return sqrt(max(0.,k*log(max(sum,1.))))/1.15;
}
// Three noise fields with their gradients, for a curl.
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
// Strands: bumps displaced by a curl field.
float strands(float3 p,int around,uint salt) {
    float3 q=p+.22*swirl(p,around,salt)+.10*swirl(p*2.,around*2,salt+1);
    return bumps(q,around,salt+2);
}
[numthreads(4,8,8)]
void csCloudNoise(uint3 id:SV_DispatchThreadID) {
    float2 v[4];
    [loop] for(int i=0;i<4;++i) {
        float3 p=(float3(4u*id.x+uint(i),id.y,id.z+uint(tiles.size.z))+.5)/tiles.size.w;
        // Amplitude per octave: .64 = 2^(1.35-2), from the fractal dimension 1.35 of the outlines of clouds (Lovejoy
        // 1982).
        float round=(bumps(p*4.,4,61)+.64*bumps(p*8.,8,71)+.41*bumps(p*16.,16,81))/2.05;
        float torn=(strands(p*4.,4,11)+.64*strands(p*8.,8,21)+.41*strands(p*16.,16,31))/2.05;
        v[i]=(float2(round,torn)-float2(.745,.724))/float2(.46,.48)+.5; // Spread to the whole range, with a mean of one half.
    }
    noiseStore(id,v);
}
#elif defined(NOISE_LEVEL)
[numthreads(4,4,4)]
void csCloudNoiseLevel(uint3 id:SV_DispatchThreadID) { // The mean of eight texels. The level below wraps, so borders need no special case.
    // The group is wider than the level of two texels. Rows outside would overwrite the next slice.
    if(any(id.yz>=uint(tiles.size.w))) return;
    float2 v[4]; float n=float(tiles.size.w);
    [unroll] for(int i=0;i<4;++i) v[i]=cloudNoise.SampleLevel(wrap,(float3(4u*id.x+uint(i),id.yz)+.5)/n,0);
    noiseStore(id,v);
}
#else

// ---- Bodies -------------------------------------------------------------------------------------------------------
struct Puff { float4 head, foot; float soft; }; // Centre in the air frame and radius, above and on the base.
// The threads of a group collect their puffs together. Each column then keeps the near ones.
static const uint LISTED=224u;
static const int PUFFS=64;
groupshared Puff listed[LISTED];
groupshared Atomic<uint> listedCount, listedFree;
groupshared uint listedAll;
groupshared float listedAway;
static uint puffs[PUFFS];
static int puffCount;
static float puffTop;  // The highest point of the puffs in the list.
static float puffBlend; // Width of the creases between puffs, larger for wide puffs.
static float puffFree; // Lower bound of the distance to puffs that are missing from the list. A puff that did not
    // fit counts as just out of reach, because zero would fill the whole column.

float2 cloudCell(int2 cell,float size) { return float2(cell)*size; }
int2 cloudWhole(int2 cell,float size) { return cell+cloud.unit.xy*int(CLOUD_UNIT/size+.5); }

// A smooth field of 0 to 1 with hills `size` apart.
float cloudField(float2 air,float size,uint salt) {
    float2 p=air/size, i=floor(p), f=p-i, u=f*f*(3.-2.*f);
    int2 c=cloudWhole(int2(i),size);
    float4 h=float4(cloudRand(cloudDice(c,salt)).x,cloudRand(cloudDice(c+int2(1,0),salt)).x,cloudRand(cloudDice(c+int2(0,1),salt)).x,cloudRand(cloudDice(c+int2(1,1),salt)).x);
    return lerp(lerp(h.x,h.y,u.x),lerp(h.z,h.w,u.x),u.y);
}
// Bands along a fixed direction, so the field does not rotate with the wind.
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
// What a caller's map asks for here. x: share of the ground under heaps, over the most that heaps can cover. y: share of
// the rest that a sheet covers. The CPU splits the cover of the whole sky by the same rule.
static const float CLOUD_HEAPED=.34;
float2 cloudAsked(float2 air) {
    float s=cloudMap.SampleLevel(smooth,(air+cloud.map.xy)/cloud.map.z,0).x, h=min(s*cloud.rain.w,CLOUD_HEAPED);
    float rest=saturate(1.-(1.-s)/(1.-h));
    return float2(h/CLOUD_HEAPED,rest*lerp(1.,smoothstep(0.,.12,rest),cloud.rain.w));
}
// Subsidence around a storm, which keeps other clouds small and few.
float cloudSinks(float2 air) {
    float c=1.;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i];
        if(a.z>0.) c*=lerp(1.,smoothstep(2.,5.,length(air-a.xy)/a.z),.9*smoothstep(0.,.2,a.w)*(1.-smoothstep(.8,1.,a.w)));
    }
    return c;
}
// Local density of the heaps. The CPU chooses heaps.x so that they cover the requested share of the ground.
float cloudCrowd(float2 air) {
    float c=cloud.heaps.x;
    float g=.6*cloudField(air,12.,40)+.4*cloudField(air,4.8,41);
    c*=lerp(1.,2.*smoothstep(.3,.7,g),cloud.habit.x);
    if(cloud.habit.y>0.) c*=lerp(1.,2.*smoothstep(.3,.7,cloudStreet(air,3.2,42)),cloud.habit.y);
    if(cloud.map.w>0.) c=lerp(c,cloud.rain.z*log(1.-.75*cloudAsked(air).x)/log(.25),cloud.map.w);
    if(cloud.reach.w>0.) c*=cloudSinks(air);
    return c;
}
// Offset of the common height of the bases, 40 m up or down over kilometres.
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
    float r=size*lerp(.2,.45,pow(b.x,cloud.habit.z))*sqrt(grown);
    float small=1.-smoothstep(.1,.6,r); // Small clouds are flat and partly dissolved.
    float most=2.*r*cloud.heaps.w*lerp(.6,1.5,b.y)*lerp(1.,.45,small);
    h.high=cloud.heaps.z*(1.-exp(-1.2*most/cloud.heaps.z))*lerp(.35,1.,up)*sqrt(grown);
    h.fall=max(h.fall,.75*small*b.z);
    h.radius=r*lerp(.65,1.,up)*(1.-.3*smoothstep(.62,1.,age))*smoothstep(0.,.06,age)*(1.-smoothstep(.94,1.,age));
    return h.radius>.02;
}
// How far a column is from a puff, less the highest lobe that may grow on it.
float cloudAway(Puff p,float2 air) {
    float2 lean=p.head.xz-p.foot.xz, d=air-p.foot.xz;
    return length(d-lean*saturate(dot(d,lean)/max(1e-6,dot(lean,lean))))-p.head.w*1.5;
}
// `tail`: how far a puff that does not stand on the base reaches down, to the one below it.
void cloudPuff(float2 foot,float floorHere,float z,float r,float soft,bool stands,float tail,float2 air,float margin) {
    if(r<.015) return;
    Puff p;
    float y=max(z-r,-.25*r);
    p.head=float4(foot.x+cloud.wind.x*cloud.habit.w*max(0.,y),floorHere+y,foot.y+cloud.wind.y*cloud.habit.w*max(0.,y),r);
    float from=max(0.,y-tail);
    p.foot=stands ? float4(foot.x,floorHere-.25*r,foot.y,r*1.15) // The base is the widest part.
        : float4(foot.x+cloud.wind.x*cloud.habit.w*from,floorHere+from,foot.y+cloud.wind.y*cloud.habit.w*from,.9*r);
    p.soft=soft;
    float away=cloudAway(p,air);
    if(away>margin) { puffFree=min(puffFree,away); return; }
    uint n=listedCount.add(1u);
    if(n<LISTED) listed[n]=p; else puffFree=min(puffFree,margin);
}
// Dissolution of a part of a cloud: increases with its age and on the downwind side.
float cloudAged(Heap h,float2 off) {
    return saturate(h.fall+cloud.weave.y*.6*smoothstep(-.2,.9,dot(off,cloud.wind.xy)/h.radius));
}
// `plain`: fewer parts, for texels that do not resolve a small cloud.
void cloudPuffs(Heap h,int level,float floorHere,float2 air,float margin,bool plain) {
    plain=plain && level<2;
    float3 b=cloudRand(cloudDice(h.whole,h.salt+33u));
    float turn=b.x*2.*SKY_PI, stretch=lerp(1.,1.8,b.y);
    float2 long=float2(cos(turn),sin(turn));
    // Low domes that persist for the life of the cloud and form its base.
    int domes=2+level;
    [loop] for(int i=0;i<5;++i) {
        if(i>=domes) break;
        float3 c=cloudRand(cloudDice(h.whole,h.salt+1024u*uint(i+1)));
        float away=sqrt((float(i)+.6*c.x)/float(domes)), w=2.39996323*float(i)+1.5*c.y;
        float2 off=float2(cos(w),sin(w))*away*.7*h.radius;
        off+=long*dot(off,long)*(stretch-1.);
        float r=h.radius*lerp(.45,.68,c.z)*lerp(1.,.75,away);
        cloudPuff(h.centre+off,floorHere,min(h.high,1.3*r)*(plain?1.:lerp(.3,.75,c.x)),r,cloudAged(h,off),true,0.,air,margin);
    }
    if(plain) return;
    // Towers of puffs that rise in succession.
    int towers=1+level, stages=level<3?4:5;
    float span=float(h.life)/float(3+level);
    [loop] for(int k=0;k<4;++k) {
        if(k>=towers) break;
        float3 c=cloudRand(cloudDice(h.whole,h.salt+1024u*uint(k+9)));
        float away=k==0 ? .15*c.x : lerp(.35,.8,c.x), w=2.39996323*float(k)+2.*c.y+turn;
        float2 off=float2(cos(w),sin(w))*away*.7*h.radius;
        off+=long*dot(off,long)*(stretch-1.);
        float wide=h.radius*lerp(.3,.48,c.z)*lerp(1.,.75,away), high=min(5.*wide,h.high*lerp(.65,1.,c.y)*(1.-.55*away*away)); // Limits the aspect ratio, so that puffs stay merged.
        [loop] for(int j=0;j<5;++j) {
            if(j>=stages) break;
            float f=(float(h.since%uint(span))+h.part)/span+(float(j)+.6*c.x)/float(stages);
            uint again=h.since/uint(span)+(f>=1.?0u:1u); f=frac(f);
            float3 e=cloudRand(cloudDice(h.whole,h.salt+1024u*(16u+uint(k*8+j)+64u*again)));
            float r=wide*lerp(.8,1.15,e.x)*lerp(1.1,.72,f)*smoothstep(0.,.2,f)*(1.-smoothstep(.82,1.,f));
            float z=high*(1.-pow(1.-f,1.7))*lerp(.85,1.,e.z);
            float below=high*(pow(min(1.,1.-f+1./float(stages)),1.7)-pow(1.-f,1.7)); // To the puff that follows.
            float2 sway=(e.yz-.5)*.8*wide*smoothstep(0.,.3,f);
            cloudPuff(h.centre+off+sway,floorHere,z,r,max(cloudAged(h,off+sway)*(1.-.6*f),.8*smoothstep(.72,1.,f)),z<1.6*r,max(.3*r,below-.5*r),air,margin);
        }
    }
    // Shreds beside the base, mostly downwind.
    [loop] for(int m=0;m<4;++m) {
        float3 c=cloudRand(cloudDice(h.whole,h.salt+1024u*uint(m+700)));
        float w=6.2831853*c.x, r=h.radius*lerp(.08,.2,c.z);
        float2 way=float2(cos(w),sin(w)); way=normalize(way+.7*cloud.wind.xy+1e-4);
        cloudPuff(h.centre+way*h.radius*lerp(.85,1.35,c.y),floorHere+.35*c.z*c.y*min(h.high,h.radius),r*.5,r,1.,false,.3*r,air,margin);
    }
}
// Height of the base of a storm above the bases of other clouds. Ragged, rising toward the rim, with a lower shelf on
// the leading side.
float cloudStormFloor(float2 air) {
    float shift=0.;
    if(cloud.reach.w<=0.) return 0.;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i];
        if(a.z<=0.) continue;
        float2 d=(air-a.xy)/a.z; float q=length(d);
        if(q>2.6) continue;
        float ahead=dot(d,cloud.wind.xy)/max(.01,q), out_=q+.35*(cloudField(air,2.4,53)-.5);
        float rises=.2*smoothstep(.9,1.8,out_), band=(out_-1.15)/.2, shelf=.45*smoothstep(.35,.85,ahead)*exp(-band*band);
        float rags=.22*(cloudField(air,1.2,54)-.5)+.2*(cloudField(air,.48,55)-.5);
        shift+=(rises+rags-shelf*(cloud.storms[2*i+1].z>0.?1.:.3))*(1.-smoothstep(2.,2.6,q));
    }
    return shift;
}
// Scud below a raining cloud.
void cloudScraps(uint index,float2 air,float margin) {
    if(cloud.weave.z<=0.) return;
    int k=int(index); float size=1.2;
    if(k>=49) return;
    int2 cell=int2(floor(air/size))+int2(k%7,k/7)-3;
    int2 whole=cloudWhole(cell,size);
    uint3 v=cloudDice(whole,880u);
    uint life=600u+(v.y>>8u)%600u, t=uint(cloud.unit.z)+(v.x>>4u)%life;
    float f=(float(t%life)+cloud.place.z)/float(life);
    float3 c=cloudRand(cloudDice(whole,881u+4u*(t/life)));
    float2 at=(float2(cell)+c.xy)*size;
    float wet=max(cloudStormRain(at),cloud.rain.x);
    if(c.z>cloud.weave.z*saturate(wet*.5)) return;
    float low=(cloud.sheet.x>0.?min(cloud.sheet.y,cloud.heaps.x>0.?cloud.heaps.y:1e3):cloud.heaps.y);
    [loop] for(int i=0;i<4;++i) {
        float3 e=cloudRand(cloudDice(whole,890u+uint(i)+4u*(t/life)));
        float r=lerp(.07,.19,e.z)*smoothstep(0.,.25,f)*(1.-smoothstep(.7,1.,f));
        cloudPuff(at+(e.xy-.5)*.9,low-.12-.3*e.x*c.x,r,r,1.,false,.3*r,air,margin);
    }
}
static const float CLOUD_CELLS[4]={.6,1.2,2.4,4.8};
// Rows of cells around a place that may hold a cloud nearer than `far`. A cloud ends one cell from its centre.
int cloudRows(float far,float size) { return clamp(int(ceil(far/size+.85)),1,9); }
// Enumerates the cells within `far` of a place, over all sizes.
bool cloudPick(uint index,float2 air,float far,out int level,out int2 cell) {
    int k=int(index);
    [loop] for(level=3;level>=0;--level) { // Largest first, in case the list fills up.
        if(cloud.sizes[level]<=0.) continue;
        float size=CLOUD_CELLS[level];
        int n=2*cloudRows(far,size)+1;
        if(k<n*n) { cell=int2(floor(air/size))+int2(k%n,k/n)-n/2; return true; }
        k-=n*n;
    }
    level=0; cell=0;
    return false;
}
float cloudFrom(Heap h,float2 air) {
    float2 lean=cloud.wind.xy*cloud.habit.w*h.high, d=air-h.centre;
    return length(d-lean*saturate(dot(d,lean)/max(1e-6,dot(lean,lean))))-h.radius*2.2;
}
// All 64 members of a group call this once. Lists the puffs within `margin` of the square of `half` kilometres to each
// side of `middle`, and finds how far the others are, up to `far`.
void cloudCollect(uint member,float2 middle,float half,float margin,float far) {
    bool plain=half>.4;
    float corner=half*1.4143;
    puffFree=far+corner;
    if(member==0u) { listedCount.store(0u); listedFree.store(1000000u); }
    GroupMemoryBarrierWithGroupSync();
    if(cloud.heaps.x>0. || cloud.map.w>0.) [loop] for(uint i=0u;i<12u;++i) {
        int level; int2 cell; Heap h;
        if(!cloudPick(member+64u*i,middle,far+corner,level,cell)) break;
        if(!cloudHeap(level,cell,CLOUD_CELLS[level],h)) continue;
        float away=cloudFrom(h,middle);
        if(away>margin+corner) puffFree=min(puffFree,away);
        else cloudPuffs(h,level,cloud.heaps.y+cloudFloor(h.centre),middle,margin+corner,plain);
    }
    cloudScraps(member,middle,margin+corner);
    listedFree.min(uint(max(0.,puffFree-corner)*10000.));
    GroupMemoryBarrierWithGroupSync();
    if(member==0u) { listedAll=min(listedCount.load(),LISTED); listedAway=float(listedFree.load())/10000.; }
    GroupMemoryBarrierWithGroupSync();
}
// Keeps the puffs of the list that affect one column.
void cloudKeep(float2 air,float margin) {
    puffCount=0; puffTop=-1e3; puffFree=listedAway;
    uint all=listedAll;
    float size=0., sum=1e-6;
    [loop] for(uint i=0u;i<LISTED;++i) {
        if(i>=all) break;
        float away=cloudAway(listed[i],air), w=exp(-3.*max(-2.,away)/max(.1,listed[i].head.w));
        size+=w*listed[i].head.w; sum+=w;
        if(away<=margin && puffCount<PUFFS) { puffs[puffCount++]=i; puffTop=max(puffTop,max(listed[i].head.y+listed[i].head.w,listed[i].foot.y+listed[i].foot.w)); } else puffFree=min(puffFree,margin);
    }
    puffBlend=clamp(.07*size/sum,.025,.16);
}
float cloudJoin(float a,float b,float k) { float h=max(0.,k-abs(a-b))/k; return min(a,b)-h*h*k*.25; }

// The largest lobes, 1200, 600 and 300 m across. Their height follows the size of the puff that they grow on.
static const float CLOUD_LOBED=1.6; // Kilometres. Puffs larger than this have no larger lobes.
float cloudCrest(float r) { return .35*min(r,CLOUD_LOBED); } // The highest lobe on a puff.
float cloudLobes(float3 air,float r) {
    // The maps of a storm cannot resolve lobes below a kilometre. cloudAt adds them.
    float level=1.+2.*smoothstep(.7,1.5,r);
#if defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    return cloud.matter.w*min(r,CLOUD_LOBED)*cloudCrease(cloudNoiseAt(float3(air.xz,cloudRisen(air.y))/4.8,level).r-.5,8.);
#else
    float3 at=float3(air.xz,cloudRisen(air.y))/4.8;
    // A native fractional fetch can discard a level or round the blend weight. Keep the
    // same signed distance for the light volume and the march on both native backends.
    float where=max(0.,level-cloud.drift.w), lower=floor(where);
    float noise=cloudNoise.SampleLevel(wrap,at,lower).r;
    [branch] if(where>lower)
        noise=lerp(noise,cloudNoise.SampleLevel(wrap,at,lower+1.).r,where-lower);
    return cloud.matter.w*min(r,CLOUD_LOBED)*cloudCrease(noise-.5,8.);
#endif
}
// Distance to the heaps, how far the nearest has dissolved, and its radius. The sums do not depend on the order of the
// list, which differs from group to group.
float cloudWeight(float gap) { return exp(clamp(-gap/puffBlend,-60.,60.)); }
float2 cloudHeaps(float3 air) {
    float size=0., sum=1e-30;
    [loop] for(int i=0;i<puffCount;++i) {
        Puff p=listed[puffs[i]];
        float3 up=p.head.xyz-p.foot.xyz, d=air-p.foot.xyz;
        float t=saturate(dot(d,up)/max(1e-8,dot(up,up)));
        float w=cloudWeight(length(d-up*t)-lerp(p.foot.w,p.head.w,t));
        size+=w*p.head.w; sum+=w;
    }
    return float2(-puffBlend*log(sum),size/sum);
}
// The heaps in a column: height of their top, or outside of the widest part of the nearest, distance to their outline,
// how level the top is, and how far they have dissolved.
float4 cloudHeapsColumn(float2 air) {
    float edge=0., beside=0., soft=0., size=0., highest=-1e3, tops=1e-30, level=0., sum=1e-30;
    bool inside=false;
    [loop] for(int j=0;j<puffCount;++j) { // The highest first, so that the sums below stay in range at any height.
        Puff p=listed[puffs[j]];
        float2 lean=p.head.xz-p.foot.xz;
        float t=dot(lean,lean)>1e-6 ? saturate(dot(air-p.foot.xz,lean)/dot(lean,lean)) : 1.;
        float r=lerp(p.foot.w,p.head.w,t), d=length(air-p.foot.xz-lean*t);
        if(d<r) { highest=max(highest,lerp(p.foot.y,p.head.y,t)+sqrt(r*r-d*d)); inside=true; }
    }
    [loop] for(int i=0;i<puffCount;++i) {
        Puff p=listed[puffs[i]];
        float2 lean=p.head.xz-p.foot.xz;
        float t=dot(lean,lean)>1e-6 ? saturate(dot(air-p.foot.xz,lean)/dot(lean,lean)) : 1.;
        float r=lerp(p.foot.w,p.head.w,t), d=length(air-p.foot.xz-lean*t), middle=lerp(p.foot.y,p.head.y,t);
        if(d<r) {
            float up=sqrt(r*r-d*d), v=exp(max(-60.,(middle+up-highest)/.06));
            tops+=v; level+=v*up/r;
        }
        float w=cloudWeight(d-r); soft+=w*p.soft; beside+=w*middle; size+=w*r; sum+=w;
    }
    if(puffCount==0) return float4(0,puffFree,0,0);
    size/=sum; level/=tops;
    float high=beside/sum;
    if(inside) { // A lobe enlarges the sphere under the top: the top rises, the side does not become level.
        high=highest+.06*log(tops);
        float lobe=cloudLobes(float3(air.x,high,air.y),size), up=size*level;
        high+=sqrt(max(0.,up*up+lobe*(2.*size+lobe)))-up;
    }
    edge=-puffBlend*log(sum);
    edge-=lerp(cloudLobes(float3(air.x,.5*(high+cloud.heaps.y),air.y),size),cloudCrest(size),smoothstep(.1,.5,edge/max(.05,size)));
    return float4(high,min(edge,puffFree),level,soft/sum);
}

// Long waves across a direction, `apart` kilometres from crest to crest, with varying bends.
float cloudRoll(float2 air,float2 along,float apart,float bend) {
    float2 p=air+float2(cloud.unit.xy)*CLOUD_UNIT;
    return .5+.5*cos(6.2831853*(dot(p,float2(-along.y,along.x))/apart+bend));
}
// How much a layer is still single clouds between heaps: 1 while it covers little, 0 for a deck and where there are no heaps.
// And how much it is a field of domes: 1 for a thick layer with gaps, 0 for a thin one and for a deck.
static float cloudPatchy=0., cloudDomes=0.;
// Cells or rolls with fields that make them uneven. x: what the level cuts. y: 0 between cells, 1 in the middle of a large
// one. z: the finest field. The domes of a thick layer are `wide`: three times as large.
float3 cloudCells(float2 air,float2 bent,bool wide) {
    float size=wide?4.8:1.6, scale=size/1.6;
    float broad=cloudField(air,wide?12.:8.,67), middle=cloudField(air,wide?6.:2.4,65), fine=cloudField(air,wide?2.4:.8,66);
    int2 home=int2(floor(bent/size));
    float first=1e3, second=1e3;
    [loop] for(int k=0;k<9;++k) {
        int2 c=home+int2(k%3-1,k/3-1);
        uint3 v=cloudDice(cloudWhole(c,size),62);
        float3 r=cloudRand(v); // The centres of the cells move on small circles.
        float turn=6.2831853*(float((uint(cloud.unit.z)+(v.y>>8u))%5400u)+cloud.place.z)/5400.;
        float g=length((float2(c)+.5+(r.xy-.5)*.75)*size+.2*float2(cos(turn),sin(turn))-bent)/scale;
        if(g<first) { second=first; first=g; } else second=min(second,g);
    }
    float lump=smoothstep(0.,.7,second-first)*(1.-.4*first*first);
    if(cloud.sheet.w>0.) {
        float bend=2.5*broad+.7*middle, which=smoothstep(.35,.65,cloud.wind.w);
        float roll=lerp(cloudRoll(bent,cloud.streets.xy,1.3*scale,bend),cloudRoll(bent,cloud.streets.zw,1.3*scale,bend),which);
        lump=lerp(lump,.15+.75*roll,cloud.sheet.w);
    }
    return float3(.42*lump+.33*broad+.15*middle+.1*fine,lump,fine);
}
// A layer of cells or rolls: base above that of the state, thickness, below zero the distance to it, and torn edges.
float3 cloudSheet(float2 air) {
    cloudPatchy=0.; cloudDomes=0.;
    if(cloud.sheet.x<=0.) return float3(0,-1e3,0);
    float share=cloud.map.w>0. ? cloudAsked(air).y : 0., heads=1.; // Cover requested by the map of the caller.
    float covers=lerp(cloud.sheet.x,share,cloud.map.w);
    cloudPatchy=cloud.rain.w*(1.-smoothstep(.2,.7,covers));
    cloudDomes=smoothstep(.45,.65,cloud.sheet.z)*(1.-smoothstep(.85,.98,covers));
    float2 bent=air+.5*(float2(cloudField(air,1.2,60),cloudField(air,1.2,61))-.5);
    [branch] if(max(cloudPatchy,cloudDomes)>0.) { // The borders of the cells are straight, so isolated patches are distorted and get heads.
        float2 large=float2(cloudField(air,.6,90),cloudField(air,.6,91)), tiny=float2(cloudField(air,.3,92),cloudField(air,.3,93));
        bent+=max(cloudPatchy,cloudDomes)*(.45*(large-.5)+.25*(tiny-.5));
        heads=lerp(1.,.5+.55*large.x+.35*tiny.y,cloudPatchy);
    }
    float3 cells=0;
    [branch] if(cloudDomes<1.) cells=cloudCells(air,bent,false);
    [branch] if(cloudDomes>0.) { // A mix of two fields has a lower variance than each. It is rescaled so that the level leaves the same share.
        float3 wide=cloudCells(air,bent+1.5*(float2(cloudField(air,3.,94),cloudField(air,3.,95))-.5),true);
        float own=1.-cloudDomes, stretch=1./sqrt(own*own+cloudDomes*cloudDomes);
        cells=lerp(cells,wide,cloudDomes); cells.x=.49+(cells.x-.49)*stretch;
    }
    // The CPU chooses the level so that the asked share of the sky lies above it. A deck has steep sides and a level top,
    // a patch is a hill. A dome is higher the farther its rim is away, so it stays wider than high.
    float level=cloud.weave.w, slope=lerp(.5,.85,max(cloudPatchy,cloudDomes)), rise=lerp(3.5,2.,cloudDomes);
    if(cloud.map.w>0.) {
        float most=clamp(share,.001,.999);
        float thin=(.12+(.115-.035*cloud.sheet.w)*smoothstep(.3,.8,share))/cloud.sheet.z; // cloudLevel of the CPU, by a formula.
        level=lerp(level,.5-.32*tanh(.42*log(most/(1.-most)))-.55*smoothstep(.97,1.,share)
            +.3*(1.-smoothstep(0.,.02,share))-pow(thin,1./slope)/rise,cloud.map.w);
    }
    float over=cells.x-level, lump=cells.y, fine=cells.z;
    float thick=over>0. ? cloud.sheet.z*pow(saturate(over*rise),slope)*lerp(.5,1.25,lump)*heads : over*lerp(.8,1.6,cloudDomes);
    float relief=cloud.weave.x*(cloudField(bent,1.2,68)+.5*cloudField(bent,.6,69)-.75);
    return float3(relief-.2*min(thick,.4)*(1.-saturate(over*rise)),thick,max(.5*(1.-smoothstep(0.,.2,over)),.6*cloudPatchy*smoothstep(.45,.8,fine))); // Torn at the rim. Parts of a patch are old, as of a heap.
}
// How large the billows on a layer are, as of a heap with this radius, and how much of its sides they take.
float cloudSheetCrest(float thick) { return lerp(lerp(.35,.5,cloudPatchy),.8,cloudDomes)*saturate(2.*thick/cloud.sheet.z); }

#if defined(NEAR)
[[vk::binding(30,0)]] [format("rgba8")] WTexture2DArray<float4> cloudNearOut : register(u0);
[numthreads(8,8,1)]
void csCloudNear(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) { // One layer of the dispatch is one tile.
    int set=tiles.size.z; // The boxes around the camera, then the storms.
    bool boxed=set<int(cloud.eye.w);
    float4 tile=tiles.tiles[id.z];
    float2 storm=(float2(tile.xy)+.5)/cloud.eye.z*2.;
    float wide=boxed ? cloud.near[set].z : 2.*cloudStormPlace(int(storm.x)+2*int(storm.y)).z, most=boxed ? cloud.near[set].w : 1.;
    float step=wide/cloud.eye.z, near=min(.35,most+.03); // Puffs beyond the range of the map are ignored.
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(cloud.eye.z);
    cloudCollect(member,tile.zw+(float2(group.xy)*8.+4.)*step,4.*step,near,1.3); // The storms have volumes of their own.
    cloudKeep(air,near);
    float3 sheet=cloudSheet(air);
    float floorHere=cloud.heaps.y+cloudFloor(air)+cloudStormFloor(air), low=cloud.sheet.y+sheet.x;
    int last=int(cloud.nearRise.w)-1;
    float4 four=0;
    [loop] for(int i=0;i<128;++i) {
        if(i>last) break;
        float y=cloud.nearRise.x+cloud.nearRise.y*pow(float(i)/float(last),cloud.nearRise.z), up=y-floorHere;
        float3 at3=float3(air.x,y,air.y);
        float gap=puffFree;
        if(puffCount>0 && y-puffTop<most+cloudCrest(CLOUD_LOBED)) { // Higher up the map is empty.
            float2 h=cloudHeaps(at3);
            // Away from the surface the distance allows for the highest lobe, so a march never steps over one.
            float away=smoothstep(.2,.7,h.x/max(.05,h.y)), lobe=cloudCrest(h.y);
            if(away<1. && h.x>-2.*most-lobe) lobe=lerp(cloudLobes(at3,h.y)*smoothstep(0.,.25,up),lobe,away);
            gap=min(gap,-cloudJoin(lobe-h.x,up,.04));
        }
        if(sheet.y>-1.) {
            float g=cloudColumn(y,float4(low,low+max(0.,sheet.y),sheet.y>0.?-min(1.,4.*sheet.y)/6.:-sheet.y,0));
            float crest=cloudSheetCrest(sheet.y), loose=max(cloudPatchy,cloudDomes), beyond=smoothstep(.05,.2,g);
            g-=lerp(beyond<1.?cloudLobes(at3,crest)*smoothstep(.3-.3*loose,.8-.4*loose,(y-low)/max(.05,sheet.y)):0.,.35*crest,beyond);
            gap=cloudJoin(gap,g,.06);
        }
        int c=i%3;
        float d=saturate(.5-gap/(2.*most));
        if(c==0) {
            four.w=d;
            if(i>0) cloudNearOut.Store(uint3(at,uint(i/3-1+set*last/3)),four);
            four.x=d;
        } else if(c==1) four.y=d; else four.z=d;
    }
}
#endif

#if defined(STORM)
[[vk::binding(30,0)]] [format("rgba8")] WTexture2DArray<float4> cloudBodiesOut : register(u0);
// Thickness of the anvil of a storm over a place, below zero the distance to it.
float stormAnvil(int i,float2 air) {
    float4 a=cloud.storms[2*i], b=cloud.storms[2*i+1];
    if(a.z<=0. || a.w<=.25 || a.w>=1. || b.y<=0.) return -3.;
    // Ice from the tower spreads upwind to the stagnation point, pi/2 times as far to the sides, and trails downwind
    // (Rankine half-body). Before that, and in still air, the anvil is a disc that grows with its age.
    float root=cloudStormRoot(a.z,b.x-cloud.heaps.y), r=root/ANVIL_ROOT, wind=max(2.,(b.y-ANVIL_STILL*r)/ANVIL_HOURS), ahead=ANVIL_SOURCE*r*r/wind;
    float round=min(r*sqrt(.85+18.*(a.w-.25)),max(root,.5*b.y)), up=min(clamp(ahead,root,round),1.8*a.z), beside=clamp(1.57*ahead,root,round);
    float far=max(b.y*lerp(.15,1.,smoothstep(.25,.75,a.w)),root);
    float2 d=air-a.xy-cloud.wind.xy*cloud.habit.w*(b.x-cloud.heaps.y);
    float x=dot(d,cloud.wind.xy), y=dot(d,float2(-cloud.wind.y,cloud.wind.x)), down=max(0.,x), out_=saturate(down/far);
    float wide=beside*(1.+down/(down+2.4*ahead)), half=wide*sqrt(1.-.9*out_*out_*out_*out_);
    // Streaks radiate from the core and spread with the rim.
    float fan=y*beside/wide;
    float streak=cloudNoise.SampleLevel(wrap,float3(x/40.,fan/6.,float(i)*.137),0).g-.5;
    float fibre=cloudNoise.SampleLevel(wrap,float3(x/26.,fan/2.2,float(i)*.291),0).g-.5;
    float lobe=cloudNoise.SampleLevel(wrap,float3(d/9.,float(i)*.413),1.).r-.5; // Near the tower the rim is a row of lobes.
    float torn=saturate(far/20.); // No streaks on a young anvil.
    float s=min((far-x)*.7,half-length(float2(min(0.,x)*half/up,y)))+torn*(streak*(1.4+.16*down)+fibre*(.7+.12*down))+1.6*lobe*(1.-smoothstep(.05,.35,out_));
    // Its underside climbs from the tower to a blunt lip. Downwind it is level and gets thin, and its rim is soft there.
    float deep=ANVIL_DEEP-ANVIL_THINS*out_*out_+ANVIL_FUNNEL*exp(-dot(d,d)/(.3*r*r));
    float soft=saturate(3.*out_), rim=smoothstep(0.,lerp(.6,1.8,soft),s); rim=lerp(sqrt(rim),rim,soft);
    // Far downwind the anvil is a translucent veil of fibres along the wind.
    float veil=(ANVIL_VEIL+.45*(1.-out_))*smoothstep(0.,.6*r+.08*down,s), thick=lerp(min(ANVIL_LIP*rim+ANVIL_CLIMB*s,deep),veil,smoothstep(.12,.5,out_));
    return s>0. ? thick*smoothstep(.25,.4,a.w)*(1.-smoothstep(.85,1.,a.w))*lerp(1.,saturate(.5+1.8*fibre+streak)*1.4+.3,torn*out_) : s;
}
// The body of a storm is a set of rising bubbles: large ones in succession up the towers, smaller ones on their upper
// surface, and a grid of heads that rises with them over both.
struct Bubble { float4 ball; float3 foot; float base; }; // Centre and radius of its head, the lower end of its tail and the radius there.
// Capacity for all large bubbles and for the largest number of small ones in a storm of any size. Shared memory of a
// group is limited to 16 KB.
static const uint BIGS=100u, SMALLS=480u, HEADS=336u;
groupshared Bubble bigs[BIGS];
groupshared float4 smalls[SMALLS], heads[HEADS];
groupshared Atomic<uint> bigCount, smallCount, headCount;
groupshared uint bigAll, smallAll, headAll;
static float stormR, stormHigh, stormFall;
// The bubbles of a storm: heaps at the base, a shelf ahead of it, a core that reaches the anvil, turrets around the
// core, a flanking line of younger towers that step down on the upwind side, and low ones around the other sides of the
// foot.
static const int STORM_HEAPS=16, STORM_SHELF=8, STORM_CORE=14, STORM_TURRETS=7, STORM_LINE=5, STORM_LOW=4, STORM_STAGES=5;
static const int STORM_BUBBLES=STORM_HEAPS+STORM_SHELF+STORM_CORE+(STORM_TURRETS+STORM_LINE+STORM_LOW)*STORM_STAGES;
// Size of the cells of the heads for a radius of the storm. It doubles with the radius, as the voxels do, and divides
// CLOUD_UNIT.
float stormHeads(float r) { return STORM_CELL*(r<4. ? .5 : r<8. ? 1. : r<16. ? 2. : 4.); }
float stormRisen(float f) { return 1.-pow(1.-saturate(f),1.5); }
bool stormBubble(int index,int n,out Bubble o) {
    o=(Bubble)0;
    float4 a=cloud.storms[2*index], b=cloud.storms[2*index+1];
    float low=cloud.heaps.y, r=stormR, high=stormHigh; int2 whole=int2(index);
    float own=cloudRand(cloudDice(int2(index,n),1302u)).x;
    float2 lean=cloud.wind.xy*cloud.habit.w, along=cloud.wind.xy, across=float2(-along.y,along.x);
    float2 foot; float z, ball, tail=0.; bool stands=true;
    if(n<STORM_HEAPS) {
        float3 c=cloudRand(cloudDice(whole,900u+uint(n)));
        float w=2.39996323*float(n)+c.y, out_=sqrt((float(n)+.5)/float(STORM_HEAPS));
        ball=r*lerp(.24,.4,c.z); foot=a.xy+float2(cos(w),sin(w))*out_*1.1*r; z=ball*lerp(.5,1.1,c.x)*(1.-.4*out_);
    } else if(n<STORM_HEAPS+STORM_SHELF) {
        int k=n-STORM_HEAPS; float3 c=cloudRand(cloudDice(whole,915u+uint(k)));
        float w=((float(k)+.8*(c.x-.5))/float(STORM_SHELF-1)-.5)*2.2;
        ball=r*lerp(.16,.24,c.y)*(1.-.35*abs(w)); foot=a.xy+(along*cos(w)+across*sin(w))*lerp(1.12,1.28,c.z)*r; z=.55*ball;
    } else {
        n-=STORM_HEAPS+STORM_SHELF;
        int k=n<STORM_CORE ? 0 : 1+(n-STORM_CORE)/STORM_STAGES, j=n<STORM_CORE ? n : (n-STORM_CORE)%STORM_STAGES, stages=k==0 ? STORM_CORE : STORM_STAGES;
        float3 c=cloudRand(cloudDice(whole,920u+uint(k)));
        bool line=k>STORM_TURRETS; float part=line ? (float(k-STORM_TURRETS)-.5+.5*(c.y-.5))/float(STORM_LINE) : (float(k)-.5)/float(STORM_TURRETS);
        float turn=line ? atan2(-along.y,-along.x)+.35+(c.x-.5)*.9 : 2.39996323*float(k)+1.1*(c.x-.5);
        float out_=k==0 ? 0. : line ? lerp(.8,1.75,part) : lerp(.42,.85,part);
        float wide=k==0 ? cloudStormCore(r,high) : r*(line ? lerp(.24,.13,part) : lerp(.27,.17,frac(c.z+.618*float(k))));
        // Limits the aspect ratio. Towers are taller toward the middle.
        float tall=min(5.5*wide,high*(line ? lerp(.55,.1,part)*lerp(.8,1.15,c.z) : lerp(.92,.34,part)*lerp(.78,1.08,c.y)));
        if(k>STORM_TURRETS+STORM_LINE) {
            float side=float(k-STORM_TURRETS-STORM_LINE)-2.5;
            turn=atan2(along.y,along.x)+1.35*side+.9*(c.x-.5); out_=lerp(.95,1.5,c.z); wide=r*lerp(.2,.13,c.z); tall=min(5.5*wide,high*lerp(.14,.42,c.y));
        }
        if(k==0) tall=high;
        foot=a.xy+float2(cos(turn),sin(turn))*out_*r;
        uint span=k==0 ? 3600u : 2400u;
        float f=frac((float((uint(cloud.unit.z)+uint(k)*311u)%span)+cloud.place.z)/float(span)+(float(j)+.5*c.z)/float(stages));
        float3 e=cloudRand(cloudDice(whole,1000u+uint(k*16+j)));
        // Wide at the foot, narrow above it and round at the top. Bubbles of the core diverge below the anvil.
        float form=lerp(1.2,k==0 ? .95 : .82,smoothstep(0.,.5,f))+(k==0 ? 0. : .28)*smoothstep(.5,.88,f);
        ball=wide*lerp(.8,1.2,e.x)*form*smoothstep(0.,.12,f)*(1.-smoothstep(.88,1.,f));
        if(k==0) { float w=2.39996323*float(j)+c.x; foot+=float2(cos(w),sin(w))*.55*r*smoothstep(.25,.85,f); }
        z=tall*stormRisen(f); foot+=(e.yz-.5)*.6*wide; stands=z<1.6*ball;
        tail=max(.3*ball,z-tall*stormRisen(f-1./float(stages))-.6*ball); // Down to the one below.
    }
    // At the end of a storm its bubbles shrink from the base upward, each at its own time.
    ball*=1.-.9*smoothstep(0.,1.,3.*stormFall-2.*z/high+.9*(own-.5)*saturate(4.*stormFall));
    if(ball<.05) return false;
    float y=max(z-ball,-.25*ball), from=max(0.,y-tail);
    o.ball=float4(foot.x+lean.x*max(0.,y),low+y,foot.y+lean.y*max(0.,y),ball);
    o.foot=stands ? float3(foot.x,low-.25*ball,foot.y) : float3(foot.x+lean.x*from,low+from,foot.y+lean.y*from);
    o.base=stands ? 1.1*ball : .85*ball;
    return true;
}
// Bit masks of the small bubbles and the heads near the column of a thread. `nearest`: lower bound of the distance to
// all others.
static const float STORM_NEAR=.9;
static uint nearSmalls[15], nearHeads[11];
static float nearest;
struct StormSum { float sum, walls, close; float3 way, open; };
StormSum stormLarge(float3 p,float blend) {
    StormSum o; o.sum=1e-30; o.walls=1e-30; o.close=STORM_GULLY*stormR; o.way=0; o.open=0;
    [loop] for(uint i=0u;i<BIGS;++i) {
        if(i>=bigAll) break;
        Bubble b=bigs[i]; float3 up=b.ball.xyz-b.foot, d=p-b.foot;
        float t=saturate(dot(d,up)/max(1e-8,dot(up,up))); d-=up*t; float l=length(d);
        float far=l-lerp(b.base,b.ball.w,t), w=exp(clamp(-far/blend,-60.,60.)); d/=max(l,1e-4); o.sum+=w; o.way+=w*d;
        w=exp(clamp(-far/o.close,-8.,8.)); o.walls+=w; o.open+=w*d;
    }
    return o;
}
void stormSmall(float3 p,float blend,uint k,float best,inout StormSum o) {
    float3 d=p-smalls[k].xyz; float far=dot(d,d), near=smalls[k].w+best;
    if(near<=0. || far>near*near) return; // Most are too far away to change the sum.
    float l=sqrt(far), w=exp(clamp(-(l-smalls[k].w)/blend,-60.,60.)); o.sum+=w; o.way+=w*d/max(l,1e-4);
}
// Fills narrow gullies that are enclosed from many sides.
float stormSmooth(StormSum o,float blend) { return -blend*log(o.sum)-o.close*smoothstep(.4,.9,1.-length(o.open)/o.walls); }
// Distance to the bubbles on the list, below zero inside, and the outward direction.
float stormBody(float3 p,float blend,out float3 way) {
    StormSum o=stormLarge(p,blend); float best=6.*blend-blend*log(o.sum);
    [loop] for(uint k=0u;k<SMALLS;++k) { if(k>=smallAll) break; stormSmall(p,blend,k,best,o); }
    way=o.way/max(1e-4,length(o.way));
    return stormSmooth(o,blend);
}
// The same for the column of a thread, up to `nearest`.
float stormColumn(float3 p,float blend) {
    StormSum o=stormLarge(p,blend); float best=6.*blend-blend*log(o.sum);
    [loop] for(uint i=0u;i<15u;++i) {
        uint left=nearSmalls[i];
        [loop] for(int n=0;n<32;++n) { if(left==0u) break; stormSmall(p,blend,32u*i+uint(firstbitlow(left)),best,o); left&=left-1u; }
    }
    return min(nearest,stormSmooth(o,blend));
}
float3 stormDirection(int k,int n,float turn) { // Evenly distributed over a sphere, from its top down.
    float y=1.-2.*(float(k)+.5)/float(n), s=sqrt(max(0.,1.-y*y)), a=2.39996323*float(k)+6.2831853*turn;
    return float3(s*cos(a),y,s*sin(a));
}
// Distance to the storm at a place of the column of a thread, with its heads and its base. `large`: of the heads, against
// those of a usual storm.
float stormHere(float3 p,float large) {
    float body=bigAll==0u ? nearest : stormColumn(p,STORM_BLEND), d=body-.25*large;
    if(body<.55*large && body>-.5*large) {
        float sum=exp(-body/STORM_CREASE);
        [loop] for(uint i=0u;i<11u;++i) {
            uint left=nearHeads[i];
            [loop] for(int n=0;n<32;++n) {
                if(left==0u) break;
                float4 h=heads[32u*i+uint(firstbitlow(left))]; left&=left-1u;
                float3 off=p-h.xyz; float far=dot(off,off), near=h.w+.3;
                if(far<near*near) sum+=exp(-(sqrt(far)-h.w)/STORM_CREASE);
            }
        }
        d=lerp(min(-STORM_CREASE*log(sum),.45*large),body-.25*large,smoothstep(.4,.55,body/large));
    }
    if(p.y<cloud.heaps.y+2.5) d=-cloudJoin(-d,p.y-(cloud.heaps.y+cloudFloor(p.xz)+cloudStormFloor(p.xz)),.1);
    return d;
}
// Mirrors CloudSizes::stormParts. The heights of a storm are split into this many parts, which keeps the lists of a
// group short. The anvil is one more part.
static const int STORM_PARTS=7;
[numthreads(8,8,1)]
void csCloudStorm(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) { // One layer of the dispatch is one part of a tile.
    float4 tile=tiles.tiles[id.z];
    float half=float(tiles.size.w); int index=int(tile.w+.5), part=int(tile.z+.5);
    float4 a=cloud.storms[2*index], b=cloud.storms[2*index+1];
    float grow=smoothstep(0.,.3,a.w), fall=smoothstep(.7,1.,a.w); bool flat=part==STORM_PARTS, stands=a.z>0. && a.w>0. && a.w<1. && !flat;
    stormFall=fall; stormR=a.z*lerp(.45,1.,grow)*(1.-.3*fall); stormHigh=(b.x-cloud.heaps.y)*lerp(.2,1.,grow);
    float2 own=(tile.xy+float2(id.xy)+.5)/half-.5, middle=(tile.xy+float2(group.xy)*8.+4.)/half-.5, reaches=cloudStormRise(index);
    int layers=(int(cloud.maps.w)-1)/3, first=(layers+1)*int(cloud.slots[index]), each=(layers+STORM_PARTS-1)/STORM_PARTS, count=min(each,layers-each*part);
    float step=(reaches.y-reaches.x)/(cloud.maps.w-1.), foot=cloudStormBox(index,cloud.heaps.y).z, corner=1.42*4./half*foot;
    float size=stormHeads(a.z*192./half), rise=4.*cloud.drift.z; int around=int(CLOUD_UNIT/size+.5);
    float low=reaches.x+step*float(3*each*part), high=low+step*float(3*each);
    if(member==0u) { bigCount.store(0u); smallCount.store(0u); headCount.store(0u); }
    GroupMemoryBarrierWithGroupSync();
    // The bubbles that come near the columns of the group, which lean as the storm does. `margin`: how far a head may
    // stand from a column, and as much again for what it stands on.
    float margin=2.*size+.2;
    [loop] for(int m=int(member);m<STORM_BUBBLES;m+=64) {
        Bubble o;
        if(!stands || !stormBubble(index,m,o)) continue;
        float reach=max(o.ball.w,o.base), y0=max(low,min(o.foot.y,o.ball.y)-reach-margin), y1=min(high,max(o.foot.y,o.ball.y)+reach+margin);
        if(y1<y0) continue;
        // The columns and the axis are nearly straight, so testing the ends of the relevant part is sufficient.
        float3 end0=cloudStormBox(index,y0), end1=cloudStormBox(index,y1); float2 axis=o.ball.xz-o.foot.xz; float tall=max(1e-3,o.ball.y-o.foot.y);
        float2 off0=end0.xy+middle*end0.z-(o.foot.xz+axis*saturate((y0-o.foot.y)/tall)), off1=end1.xy+middle*end1.z-(o.foot.xz+axis*saturate((y1-o.foot.y)/tall)), go=off1-off0;
        float away=length(off0+go*saturate(-dot(off0,go)/max(1e-6,dot(go,go))));
        if(away>1.6*reach+margin+corner) continue;
        if(away<reach+margin+corner) { uint n=bigCount.add(1u); if(n<BIGS) bigs[n]=o; }
        // Smaller bubbles, few large and many small, on the upper surface and along the tail. Fewer on a young or a
        // narrow storm, where they would overlap.
        float3 e=cloudRand(cloudDice(int2(index,m),1300u));
        float odd=smoothstep(.45,1.,min(stormR/stormHeads(a.z)/4.5,a.z/2.4)), even=smoothstep(.15,.4,a.z/2.4);
        [loop] for(int k=0;k<STORM_RIDERS;++k) {
            float3 c=cloudRand(cloudDice(int2(index*128+m,k),1301u));
            float3 d=normalize(stormDirection(k,STORM_RIDERS+STORM_RIDERS/3,e.x)+.45*(c-.5));
            float down=k<STORM_RIDERS-5 ? 0. : .2+.7*c.z, wide=lerp(o.ball.w,o.base,down), s=o.ball.w*lerp(.2,.62,c.x*c.x*c.x)*((k&1)!=0 ? odd : even);
            if(s<1.3*foot/min(half,192.)) continue; // Smaller than a voxel, or too many for a list.
            if(down>0.) d=normalize(float3(d.x,.3*d.y,d.z));
            float4 rider=float4(lerp(o.ball.xyz,o.foot,down)+d*(wide-s*lerp(.1,.55,c.y)),s);
            if(rider.y+s+margin<low || rider.y-s-margin>high) continue;
            float3 box=cloudStormBox(index,clamp(rider.y,low,high));
            float2 apart=max(0.,float2(length(box.xy+middle*box.z-rider.xz)-corner,max(low-rider.y,rider.y-high)));
            if(length(apart)-s<margin) { uint n=smallCount.add(1u); if(n<SMALLS) smalls[n]=rider; }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if(member==0u) { bigAll=min(bigCount.load(),BIGS); smallAll=min(smallCount.load(),SMALLS); }
    GroupMemoryBarrierWithGroupSync();
    // One head for each cell near the surface, moved onto it. It fades with its distance to the surface. The cells that
    // can reach the group are found first, which balances the work of the threads.
    int under=int(floor((low-rise)/size))-2; float near=1.4*size+.1;
    [loop] for(int k=int(member);k<8*8*12;k+=64) {
        if(bigAll==0u) break;
        float level=(float(under+k/64)+.5)*size+rise; float3 box=cloudStormBox(index,clamp(level,low,high));
        int3 c=int3(int2(floor((box.xy+middle*box.z)/size+.5)),under+k/64)+int3(k%8-4,(k/8)%8-4,0);
        float3 v=cloudRand(cloudDice(cloudWhole(c.xy,size),1400u+uint(((c.z%around)+around)%around)));
        float3 m=(float3(c.x,c.z,c.y)+.5+.8*(v-.5))*size; m.y+=rise;
        box=cloudStormBox(index,clamp(m.y,low,high));
        if(m.y<low-near || m.y>high+near || length(box.xy+middle*box.z-m.xz)>corner+near) continue;
        uint h=headCount.add(1u); if(h<HEADS) heads[h]=float4(m,frac(v.x*17.3));
    }
    GroupMemoryBarrierWithGroupSync();
    if(member==0u) headAll=min(headCount.load(),HEADS);
    GroupMemoryBarrierWithGroupSync();
    [loop] for(uint h=member;h<HEADS;h+=64u) {
        if(h>=headAll) break;
        float3 m=heads[h].xyz, n; float u=heads[h].w, deep=stormBody(m,STORM_BLEND,n), here=1.-smoothstep(.45*size,.75*size,abs(deep)), r=0.;
        if(here>0.) {
            r=size*lerp(.26,.8,u*u)*lerp(.5,1.,cloudBoils(m))*here*lerp(.55,1.,smoothstep(-.7,.2,n.y))*(1.-.85*smoothstep(cloud.reach.w-2.6,cloud.reach.w-.6,m.y)*(1.-smoothstep(cloud.reach.w-.2,cloud.reach.w+.2,m.y)));
            m-=n*(deep+.3*r); deep=stormBody(m,STORM_BLEND,n)+.3*r; // Second iteration, for heads near a crease.
            r*=1.-smoothstep(.2,.5,abs(deep)/max(r,.01)); m-=n*deep;
        }
        heads[h]=float4(m,r<.02 ? 0. : r);
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if(flat) { // The last part of a tile is the map of the anvil.
        float3 m=cloudAnvilPlace(index); float v=stormAnvil(index,m.xy+2.*m.z*(cloud.wind.xy*own.x+float2(-cloud.wind.y,cloud.wind.x)*own.y));
        cloudBodiesOut.Store(uint3(uint2(tile.xy)+id.xy,uint(first+layers)),float4(saturate(v),saturate((v-1.)/3.),saturate(-v/3.),0.));
        return;
    }
    // Bubbles that can touch this column. It is nearly straight, so testing its two ends is sufficient.
    float3 end0=cloudStormBox(index,low), end1=cloudStormBox(index,high);
    float3 from=float3(end0.x+own.x*end0.z,low,end0.y+own.y*end0.z), along=float3(end1.x+own.x*end1.z,high,end1.y+own.y*end1.z)-from; float one=1./dot(along,along);
    nearest=margin;
    [loop] for(uint i=0u;i<15u;++i) {
        uint bits=0u;
        [loop] for(uint n=0u;n<32u;++n) {
            uint k=32u*i+n; if(k>=smallAll) break;
            float3 d=smalls[k].xyz-from; d-=along*saturate(dot(d,along)*one); float far=length(d)-smalls[k].w;
            if(far<STORM_NEAR) bits|=1u<<n; else nearest=min(nearest,far);
        }
        nearSmalls[i]=bits;
    }
    [loop] for(uint i=0u;i<11u;++i) {
        uint bits=0u;
        [loop] for(uint n=0u;n<32u;++n) {
            uint k=32u*i+n; if(k>=headAll) break;
            float3 d=heads[k].xyz-from; d-=along*saturate(dot(d,along)*one); float far=heads[k].w+.3;
            if(heads[k].w>0. && dot(d,d)<far*far) bits|=1u<<n;
        }
        nearHeads[i]=bits;
    }
    // Four heights share a texel. Away from the surface the two between are the mean of the others.
    float4 four=0; float3 box=cloudStormBox(index,low); float large=max(1.,size/STORM_CELL);
    four.w=stormHere(float3(box.x+own.x*box.z,low,box.y+own.y*box.z),large);
    [loop] for(int j=0;j<32;++j) {
        if(j>=count) break;
        four.x=four.w; four.y=9.;
        [loop] for(int i=3;i>0;--i) {
            if(i<3 && four.y>8.) { four.y=lerp(four.x,four.w,1./3.); four.z=lerp(four.x,four.w,2./3.); if(min(abs(four.x),abs(four.w))>3.2*step && four.x*four.w>0.) break; }
            float y=low+step*float(3*j+i), d; box=cloudStormBox(index,y); d=stormHere(float3(box.x+own.x*box.z,y,box.y+own.y*box.z),large);
            if(i==3) four.w=d; else if(i==2) four.z=d; else four.y=d;
        }
        cloudBodiesOut.Store(uint3(uint2(tile.xy)+id.xy,uint(first+each*part+j)),float4(stormPacked(four.x),stormPacked(four.y),stormPacked(four.z),stormPacked(four.w)));
    }
}
#endif

float4 cloudFarColumn(float2 air) {
    float low=cloud.heaps.y+cloudFloor(air)+cloudStormFloor(air);
    float4 h=cloudHeapsColumn(air); float3 s=cloudSheet(air);
    // Inside, z holds how level the top is instead of a distance. Both are zero on the outline.
    float4 o=float4(low,max(low,h.x),h.y>0.?h.y:-h.z*h.z/6.,h.w);
    if(-s.y<h.y) { // The sheet is nearer.
        low=cloud.sheet.y+s.x;
        float top=low+max(0.,s.y);
        top+=cloudLobes(float3(air.x,top,air.y),cloudSheetCrest(s.y));
        float edge=s.y>0.?-min(1.,4.*s.y)/6.:-s.y;
        // A column holds one cloud: the thicker one of two with clear air between them.
        bool apart=h.y>=0. || low>o.y+.05;
        if(!apart) o=float4(min(low,o.x),max(top,o.y),min(edge,o.z),s.z);
        else if(h.y>=0. || top-low>o.y-o.x) o=float4(low,top,edge,s.z);
    }
    return o;
}
#if defined(FAR)
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2DArray<float4> cloudFarOut : register(u0);
[numthreads(8,8,1)]
void csCloudFar(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) {
    float4 place=tiles.size.z>0?cloud.farWide:cloud.farPlace, tile=tiles.tiles[id.z];
    float step=place.z/place.w;
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(place.w);
    cloudCollect(member,tile.zw+(float2(group.xy)*8.+4.)*step,4.*step,.35,1.); // The storms have volumes of their own.
    cloudKeep(air,.35);
    float4 here=cloudFarColumn(air);
    here.z=clamp(here.z,-1.,1.);
    cloudFarOut.Store(uint3(at,uint(tiles.size.z)),here);
}
#endif
#if defined(HIGH)
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2DArray<float4> cloudHighOut : register(u0);

// Rain of a heap as a share of SkyClouds::rain: 1 for a width of 4 km, less for smaller ones and 0 below 0.9 km, from
// full growth until it dissolves. Mirrors CloudReader::heapRain.
float cloudHeapRain(Heap h) {
    float age=(float(h.since)+h.part)/float(h.life);
    return saturate((h.radius-.45)/1.55)*smoothstep(.15,.35,age)*(1.-smoothstep(.75,.95,age));
}
// Distance from a column to the nearest whole cloud, up to `far`. wet: share of the rain that heaps let fall there.
float cloudAlone(uint member,float2 middle,float half,float2 air,float far,out float wet) {
    wet=0.;
    float corner=half*1.4143;
    if(member==0u) listedCount.store(0u);
    GroupMemoryBarrierWithGroupSync();
    if(cloud.heaps.x>0. || cloud.map.w>0.) [loop] for(uint i=0u;i<12u;++i) {
        int level; int2 cell; Heap h;
        if(!cloudPick(member+64u*i,middle,far+corner,level,cell)) break;
        if(!cloudHeap(level,cell,CLOUD_CELLS[level],h) || cloudFrom(h,middle)>far+corner) continue;
        uint n=listedCount.add(1u);
        if(n<LISTED) { listed[n].head=float4(h.centre,h.radius,h.high); listed[n].soft=cloudHeapRain(h); }
    }
    GroupMemoryBarrierWithGroupSync();
    if(member==0u) listedAll=listedCount.load();
    GroupMemoryBarrierWithGroupSync();
    uint all=listedAll;
    [loop] for(uint k=0u;k<LISTED;++k) {
        if(k>=all) break;
        Heap h=(Heap)0; h.centre=listed[k].head.xy; h.radius=listed[k].head.z; h.high=listed[k].head.w;
        far=min(far,cloudFrom(h,air));
        wet=max(wet,listed[k].soft*smoothstep(.85,.3,length(air-h.centre)/h.radius));
    }
    return all>LISTED ? 0. : far; // The list is full, so no distance is known. The march then takes short steps.
}
[numthreads(8,8,1)]
void csCloudHigh(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) {
    float4 tile=tiles.tiles[id.z];
    float step=cloud.highPlace.z/cloud.highPlace.w;
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(cloud.highPlace.w);
    float wet, alone=cloudAlone(member,tile.zw+(float2(group.xy)*8.+4.)*step,4.*step,air,2.,wet);
    float3 sheet=cloudSheet(air);
    if(cloud.sheet.x>0.) alone=min(alone,sheet.y>0.?0.:min(.8,-sheet.y));
    // The thick parts rain: of a sheet, and the largest heaps.
    if(sheet.y>0.) wet=max(wet,smoothstep(.45,.8,sheet.y/cloud.sheet.z));
    wet*=cloud.rain.x;
    if(cloud.weave.z>0. && wet>.1) alone=0.;
    cloudHighOut.Store(uint3(at,uint(tiles.size.z)),float4(0.,sheet.y>0.?max(cloudPatchy,cloudDomes):1.,max(0.,alone-CLOUD_FRINGE-.75*step),wet));
}
#endif
#endif
