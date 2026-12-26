// The passes that make the noise and the maps of open-sky-cloud-shape.slang, which explains them.
//   csCloudNoise       a slab of the noise at full size. csCloudNoiseLevel  the next smaller level.
//   csCloudNear, csCloudFar, csCloudHigh   the tiles of a map that are due.
#include "open-sky-cloud-shape.slang"

struct CloudTiles {
    int4 size;        // x: texels along the side of a tile. y: number of tiles. z: first layer or level. w: texels of the map.
    Rows<15> tiles;   // xy: first texel. zw: its corner in the air frame.
};
[[vk::binding(9,0)]] ConstantBuffer<CloudTiles> tiles : register(b2);

#if defined(NOISE) || defined(NOISE_LEVEL)
// Texels of two bytes cannot be written in place everywhere. So they go into a buffer, in rows of 256 bytes, and are
// copied from there. An element holds four texels that lie beside each other.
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
// Round bumps with creases between them: every cell holds a ball of its own size and the largest wins. The creases are
// narrow here and wide there, or all would be lines of one width.
float bumps(float3 p,int around,uint salt) {
    int3 cell=int3(floor(p)); float3 f=p-float3(cell);
    float3 way=2.*SKY_PI*p/float(around);
    float k=lerp(.03,.16,.5+.5*sin(way.x+1.7*sin(way.y+float(salt)))*sin(way.z+1.3*sin(way.x))), sum=0.;
    [loop] for(int z=-1;z<=1;++z) [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        uint3 v=noiseDice(cell+int3(x,y,z),around,salt);
        float3 r=float3(v>>8u)/16777216.;
        float3 d=float3(x,y,z)+.5+(r-.5)*.9-f;
        float size=lerp(.75,1.15,frac(r.x*97.+r.y*61.));
        sum+=exp((size*size-dot(d,d))/k);
    }
    return sqrt(max(0.,k*log(max(sum,1.))))/1.15;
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
[numthreads(4,8,8)]
void csCloudNoise(uint3 id:SV_DispatchThreadID) {
    float2 v[4];
    [loop] for(int i=0;i<4;++i) {
        float3 p=(float3(4u*id.x+uint(i),id.y,id.z+uint(tiles.size.z))+.5)/tiles.size.w;
        // Each half as wide octave keeps .64 of the height: outlines of real clouds have a dimension of 1.35, and 2^(1.35-2) is .64.
        float round=(bumps(p*4.,4,61)+.64*bumps(p*8.,8,71)+.41*bumps(p*16.,16,81))/2.05;
        float torn=(strands(p*4.,4,11)+.64*strands(p*8.,8,21)+.41*strands(p*16.,16,31))/2.05;
        v[i]=(float2(round,torn)-float2(.745,.724))/float2(.46,.48)+.5; // Spread to the whole range, with a mean of one half.
    }
    noiseStore(id,v);
}
#elif defined(NOISE_LEVEL)
[numthreads(4,4,4)]
void csCloudNoiseLevel(uint3 id:SV_DispatchThreadID) { // The mean of eight. The level below repeats, so nothing is lost at the border.
    float2 v[4]; float n=float(tiles.size.w);
    [unroll] for(int i=0;i<4;++i) v[i]=cloudNoise.SampleLevel(wrap,(float3(4u*id.x+uint(i),id.yz)+.5)/n,0);
    noiseStore(id,v);
}
#else

// ---- Bodies -------------------------------------------------------------------------------------------------------
struct Puff { float4 head, foot; float soft; }; // Centre in the air frame and radius, above and on the base.
// The columns of a group collect their puffs together. Each then keeps those near itself.
static const uint LISTED=224u;
static const int PUFFS=64;
groupshared Puff listed[LISTED];
groupshared Atomic<uint> listedCount, listedFree;
groupshared uint listedAll;
groupshared float listedAway;
static uint puffs[PUFFS];
static int puffCount;
static float puffTop;  // The highest point of the puffs in the list.
static float puffBlend; // Width of the creases between puffs: wide ones have wide creases.
static float puffFree; // No puff that is missing from the list is nearer than this.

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
// What a caller's map asks for here. x: share of the ground under heaps, over the most that heaps can cover. y: share of
// the rest that a sheet covers. The CPU splits the cover of the whole sky by the same rule.
static const float CLOUD_HEAPED=.34;
float2 cloudAsked(float2 air) {
    float s=cloudMap.SampleLevel(smooth,(air+cloud.map.xy)/cloud.map.z,0).x, h=min(s*cloud.rain.w,CLOUD_HEAPED);
    float rest=saturate(1.-(1.-s)/(1.-h));
    return float2(h/CLOUD_HEAPED,rest*lerp(1.,smoothstep(0.,.12,rest),cloud.rain.w));
}
// Air sinks around a storm and keeps other clouds small and few there.
float cloudSinks(float2 air) {
    float c=1.;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i];
        if(a.z>0.) c*=lerp(1.,smoothstep(2.,5.,length(air-a.xy)/a.z),.9*smoothstep(0.,.2,a.w)*(1.-smoothstep(.8,1.,a.w)));
    }
    return c;
}
// How crowded the heaps are here. The CPU chooses heaps.x so that they cover the asked share of the ground.
float cloudCrowd(float2 air) {
    float c=cloud.heaps.x;
    float g=.6*cloudField(air,12.,40)+.4*cloudField(air,4.8,41);
    c*=lerp(1.,2.*smoothstep(.3,.7,g),cloud.habit.x);
    if(cloud.habit.y>0.) c*=lerp(1.,2.*smoothstep(.3,.7,cloudStreet(air,3.2,42)),cloud.habit.y);
    if(cloud.map.w>0.) c=lerp(c,cloud.rain.z*log(1.-.75*cloudAsked(air).x)/log(.25),cloud.map.w);
    if(cloud.reach.w>0.) c*=cloudSinks(air);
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
    float r=size*lerp(.2,.45,pow(b.x,cloud.habit.z))*sqrt(grown);
    float small=1.-smoothstep(.1,.6,r); // Small clouds stay flat and are half gone.
    float most=2.*r*cloud.heaps.w*lerp(.6,1.5,b.y)*lerp(1.,.45,small);
    h.high=cloud.heaps.z*(1.-exp(-1.2*most/cloud.heaps.z))*lerp(.35,1.,up)*sqrt(grown); // Never quite as tall as the tallest.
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
    if(n<LISTED) listed[n]=p; else puffFree=min(puffFree,max(0.,away));
}
// How torn a part of a cloud is: more with its age and on the side where the wind goes.
float cloudAged(Heap h,float2 off) {
    return saturate(h.fall+cloud.weave.y*.6*smoothstep(-.2,.9,dot(off,cloud.wind.xy)/h.radius));
}
// `plain`: for wide texels, where the parts of a small cloud would not show.
void cloudPuffs(Heap h,int level,float floorHere,float2 air,float margin,bool plain) {
    plain=plain && level<2;
    float3 b=cloudRand(cloudDice(h.whole,h.salt+33u));
    float turn=b.x*2.*SKY_PI, stretch=lerp(1.,1.8,b.y);
    float2 long=float2(cos(turn),sin(turn));
    // Low domes that stay for the life of the cloud and carry its base.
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
    // Towers of puffs that rise one after the other.
    int towers=1+level, stages=level<3?4:5;
    float span=float(h.life)/float(3+level);
    [loop] for(int k=0;k<4;++k) {
        if(k>=towers) break;
        float3 c=cloudRand(cloudDice(h.whole,h.salt+1024u*uint(k+9)));
        float away=k==0 ? .15*c.x : lerp(.35,.8,c.x), w=2.39996323*float(k)+2.*c.y+turn;
        float2 off=float2(cos(w),sin(w))*away*.7*h.radius;
        off+=long*dot(off,long)*(stretch-1.);
        float wide=h.radius*lerp(.3,.48,c.z)*lerp(1.,.75,away), high=min(5.*wide,h.high*lerp(.65,1.,c.y)*(1.-.55*away*away)); // Slimmer ones would be a string of balls.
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
    // Shreds beside the base, most of them where the wind goes.
    [loop] for(int m=0;m<4;++m) {
        float3 c=cloudRand(cloudDice(h.whole,h.salt+1024u*uint(m+700)));
        float w=6.2831853*c.x, r=h.radius*lerp(.08,.2,c.z);
        float2 way=float2(cos(w),sin(w)); way=normalize(way+.7*cloud.wind.xy+1e-4);
        cloudPuff(h.centre+way*h.radius*lerp(.85,1.35,c.y),floorHere+.35*c.z*c.y*min(h.high,h.radius),r*.5,r,1.,false,.3*r,air,margin);
    }
}
// How much higher than the bases of other clouds the base of a storm hangs. It is ragged and rises toward the rim. A shelf
// hangs lower where the storm goes to.
float cloudStormFloor(float2 air) {
    float shift=0.;
    if(cloud.reach.w<=0.) return 0.;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i];
        if(a.z<=0.) continue;
        float2 d=(air-a.xy)/a.z; float q=length(d);
        if(q>2.6) continue;
        float ahead=dot(d,cloud.wind.xy)/max(.01,q), out_=q+.35*(cloudField(air,2.4,53)-.5);
        float rises=.55*smoothstep(.75,1.7,out_), band=(out_-1.15)/.2, shelf=.45*smoothstep(.35,.85,ahead)*exp(-band*band);
        float rags=.35*(cloudField(air,1.2,54)-.5)+.2*(cloudField(air,.48,55)-.5);
        shift+=(rises+rags-shelf*(cloud.storms[2*i+1].z>0.?1.:.3))*(1.-smoothstep(2.,2.6,q));
    }
    return shift;
}
// A storm of the state: a core that reaches the anvil, towers around it, and a line of younger ones where the wind
// comes from. Its age runs from 0 to 1: it grows, stands from .3 to .7 and dissolves.
void cloudStorm(int index,float2 air,float margin) {
    float4 a=cloud.storms[2*index], b=cloud.storms[2*index+1];
    if(a.z<=0. || a.w<=0. || a.w>=1.) return;
    float grow=smoothstep(0.,.3,a.w), fall=smoothstep(.7,1.,a.w), r=a.z*lerp(.45,1.,grow)*(1.-.5*fall), low=cloud.heaps.y;
    float high=(b.x-low)*lerp(.2,1.,grow)*(1.-.35*fall);
    int2 whole=int2(int(b.w),index);
    float2 lean=cloud.wind.xy*cloud.habit.w*high, d=air-a.xy;
    float away=length(d-lean*saturate(dot(d,lean)/max(1e-6,dot(lean,lean))))-2.2*r;
    if(away>margin) { puffFree=min(puffFree,away); return; }
    [loop] for(int i=0;i<8;++i) { // The wide base.
        float3 c=cloudRand(cloudDice(whole,900u+uint(i)));
        float w=2.39996323*float(i)+c.y, out_=sqrt((float(i)+.5)/8.);
        cloudPuff(a.xy+float2(cos(w),sin(w))*out_*r,low,high*lerp(.16,.32,c.x)*(1.-.5*out_),r*lerp(.42,.6,c.z),fall,true,0.,air,margin);
    }
    // Towers. The first is the core. Five stand around it, six in the line.
    [loop] for(int k=0;k<12;++k) {
        float3 c=cloudRand(cloudDice(whole,920u+uint(k)));
        bool line=k>5;
        float turn=line ? atan2(-cloud.wind.y,-cloud.wind.x)+(c.x-.5)*1.1+.5 : 1.2566*float(k)+c.x;
        float out_=k==0 ? 0. : line ? lerp(.8,1.8,(float(k)-6.+c.y)/6.) : lerp(.45,.75,c.y);
        float tall=k==0 ? 1.03 : line ? lerp(.62,.12,(out_-.8)) : lerp(.5,.9,c.z), wide=k==0 ? .6 : line ? lerp(.36,.2,out_-.8) : .36;
        float2 foot=a.xy+float2(cos(turn),sin(turn))*out_*r;
        int stages=k==0?9:4;
        [loop] for(int j=0;j<9;++j) {
            if(j>=stages) break;
            uint span=k==0?2400u:1500u;
            float f=frac((float((uint(cloud.unit.z)+uint(k)*311u)%span)+cloud.place.z)/float(span)+(float(j)+.5*c.z)/float(stages));
            float3 e=cloudRand(cloudDice(whole,1000u+uint(k*16+j)));
            float ball=wide*r*lerp(.85,1.15,e.x)*lerp(1.1,.85,f)*smoothstep(0.,.15,f)*(1.-smoothstep(.88,1.,f))*(k==0?1.+.3*smoothstep(.55,.85,f):1.);
            float z=tall*high*(1.-pow(1.-f,1.5));
            cloudPuff(foot+(e.yz-.5)*.7*wide*r,low,z,ball,max(fall,.7*smoothstep(.85,1.,f)*(k==0?0.:1.)),z<1.6*ball,.3*ball,air,margin);
        }
    }
}
// Thickness of the anvils over a place, below zero the distance to them.
float cloudAnvils(float2 air) {
    float most=-3.;
    if(cloud.reach.w<=0.) return most;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i], b=cloud.storms[2*i+1];
        if(a.z<=0. || a.w<=.25 || a.w>=1.) continue;
        float spread=smoothstep(.25,.75,a.w), r=a.z, far=b.y*lerp(.15,1.,spread);
        float2 d=air-a.xy-cloud.wind.xy*cloud.habit.w*(b.x-cloud.heaps.y);
        float x=dot(d,cloud.wind.xy), y=dot(d,float2(-cloud.wind.y,cloud.wind.x));
        float wide=lerp(.8,1.5,spread)*r+.32*max(0.,x);
        // Streaks run out from the core, longer and finer where the wind goes.
        float streak=cloudNoise.SampleLevel(wrap,float3(x/40.,y/(6.+.2*max(0.,x)),b.w*.137),0).g-.5;
        float fibre=cloudNoise.SampleLevel(wrap,float3(x/26.,y/(2.2+.07*max(0.,x)),b.w*.291),0).g-.5;
        float s=min((far-x)*.7,min(x+lerp(1.,1.9,spread)*r,(wide-abs(y))*.95))+streak*(1.4+.12*max(0.,x))+fibre*(.7+.07*max(0.,x));
        // The core opens into it like a funnel. Then a thin sheet that ends in a veil.
        float deep=3.3*exp(-pow(max(0.,length(d)/r-.5),1.1))+.25+.45*(1.-saturate(x/max(1.,far)));
        float thick=s>0. ? deep*smoothstep(0.,.6*r+.08*max(0.,x),s)*(1.-smoothstep(.85,1.,a.w)) : s;
        most=max(most,thick);
    }
    return most;
}
// Water that falls from the storms, millimetres an hour.
float cloudStormRain(float2 air) {
    float wet=0.;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i], b=cloud.storms[2*i+1];
        if(a.z<=0. || b.z<=0.) continue;
        float d=length(air-a.xy-cloud.wind.xy*.35*a.z)/a.z;
        wet=max(wet,b.z*smoothstep(.2,.4,a.w)*(1.-smoothstep(.85,1.,a.w))*(1.-smoothstep(.3,1.,d)));
    }
    return wet;
}
// Torn scraps that drift below a raining cloud.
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
// The cells to look at for everything within `far` of a place, one after the other through all sizes.
bool cloudPick(uint index,float2 air,float far,out int level,out int2 cell) {
    int k=int(index);
    [loop] for(level=3;level>=0;--level) { // The large ones first, in case the list fills up.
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
void cloudCollect(uint member,float2 middle,float half,float margin,float far,bool storms) {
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
    if(storms && member<4u) cloudStorm(int(member),middle,margin+corner);
    cloudScraps(member,middle,margin+corner);
    listedFree.min(uint(max(0.,puffFree-corner)*10000.));
    GroupMemoryBarrierWithGroupSync();
    if(member==0u) { listedAll=min(listedCount.load(),LISTED); listedAway=float(listedFree.load())/10000.; }
    GroupMemoryBarrierWithGroupSync();
}
// The puffs of the list that matter to one column.
void cloudKeep(float2 air,float margin) {
    puffCount=0; puffTop=-1e3; puffFree=listedAway;
    uint all=listedAll;
    float size=0., sum=1e-6;
    [loop] for(uint i=0u;i<LISTED;++i) {
        if(i>=all) break;
        float away=cloudAway(listed[i],air), w=exp(-3.*max(-2.,away)/max(.1,listed[i].head.w));
        size+=w*listed[i].head.w; sum+=w;
        if(away<=margin && puffCount<PUFFS) { puffs[puffCount++]=i; puffTop=max(puffTop,max(listed[i].head.y+listed[i].head.w,listed[i].foot.y+listed[i].foot.w)); } else puffFree=min(puffFree,max(0.,away));
    }
    puffBlend=clamp(.07*size/sum,.025,.16);
}
float cloudJoin(float a,float b,float k) { float h=max(0.,k-abs(a-b))/k; return min(a,b)-h*h*k*.25; }

// The largest lobes, 1200, 600 and 300 m across. Their height follows the size of the puff that they grow on.
static const float CLOUD_LOBED=1.6; // Kilometres. Puffs larger than this have no larger lobes.
float cloudCrest(float r) { return .35*min(r,CLOUD_LOBED); } // The highest lobe on a puff.
float cloudLobes(float3 air,float r) {
    // The maps of a storm are too coarse for lobes below a kilometre: they would become pits and icicles. cloudAt has them.
    float level=1.+2.*smoothstep(.7,1.5,r);
    return cloud.matter.w*min(r,CLOUD_LOBED)*cloudCrease(cloudNoise.SampleLevel(wrap,float3(air.xz,cloudRisen(air.y))/4.8,level).r-.5,8.);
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
    if(inside) { // A lobe makes the ball under the top larger. Its top rises, but its side stays a side.
        high=highest+.06*log(tops);
        float lobe=cloudLobes(float3(air.x,high,air.y),size), up=size*level;
        high+=sqrt(max(0.,up*up+lobe*(2.*size+lobe)))-up;
    }
    edge=-puffBlend*log(sum);
    edge-=lerp(cloudLobes(float3(air.x,.5*(high+cloud.heaps.y),air.y),size),cloudCrest(size),smoothstep(.1,.5,edge/max(.05,size)));
    return float4(high,min(edge,puffFree),level,soft/sum);
}

// Long waves across a direction, `apart` kilometres from crest to crest, bent so that no two are alike.
float cloudRoll(float2 air,float2 along,float apart,float bend) {
    float2 p=air+float2(cloud.unit.xy)*CLOUD_UNIT;
    return .5+.5*cos(6.2831853*(dot(p,float2(-along.y,along.x))/apart+bend));
}
// A layer of cells or rolls: base above that of the state, thickness, below zero the distance to it, and torn edges.
float3 cloudSheet(float2 air) {
    if(cloud.sheet.x<=0.) return float3(0,-1e3,0);
    float2 bent=air+.5*(float2(cloudField(air,1.2,60),cloudField(air,1.2,61))-.5);
    float broad=cloudField(air,8.,67), middle=cloudField(air,2.4,65), fine=cloudField(air,.8,66);
    float size=1.6; int2 home=int2(floor(bent/size));
    float first=1e3, second=1e3;
    [loop] for(int k=0;k<9;++k) {
        int2 c=home+int2(k%3-1,k/3-1);
        uint3 v=cloudDice(cloudWhole(c,size),62);
        float3 r=cloudRand(v); // Every cell wanders in a small circle.
        float turn=6.2831853*(float((uint(cloud.unit.z)+(v.y>>8u))%5400u)+cloud.place.z)/5400.;
        float g=length((float2(c)+.5+(r.xy-.5)*.75)*size+.2*float2(cos(turn),sin(turn))-bent);
        if(g<first) { second=first; first=g; } else second=min(second,g);
    }
    float lump=smoothstep(0.,.7,second-first)*(1.-.4*first*first);
    if(cloud.sheet.w>0.) {
        float bend=2.5*broad+.7*middle, which=smoothstep(.35,.65,cloud.wind.w);
        float roll=lerp(cloudRoll(bent,cloud.streets.xy,1.3,bend),cloudRoll(bent,cloud.streets.zw,1.3,bend),which);
        lump=lerp(lump,.15+.75*roll,cloud.sheet.w);
    }
    // The CPU chooses the level so that the asked share of the sky lies above it.
    float level=cloud.weave.w;
    if(cloud.map.w>0.) {
        float share=cloudAsked(air).y, most=clamp(share,.001,.999);
        float thin=(.12+(.115-.035*cloud.sheet.w)*smoothstep(.3,.8,share))/cloud.sheet.z; // cloudLevel of the CPU, by a formula.
        level=lerp(level,.5-.32*tanh(.42*log(most/(1.-most)))-.55*smoothstep(.97,1.,share)
            +.3*(1.-smoothstep(0.,.02,share))-thin*thin/3.5,cloud.map.w);
    }
    float over=.42*lump+.33*broad+.15*middle+.1*fine-level;
    float thick=over>0. ? cloud.sheet.z*sqrt(saturate(over*3.5))*lerp(.5,1.25,lump) : over*.8;
    float relief=cloud.weave.x*(cloudField(bent,1.2,68)+.5*cloudField(bent,.6,69)-.75);
    return float3(relief-.2*min(thick,.4)*(1.-saturate(over*3.5)),thick,.5*(1.-smoothstep(0.,.2,over)));
}

#if defined(NEAR)
[[vk::binding(30,0)]] [format("rgba8")] WTexture2DArray<float4> cloudNearOut : register(u0);
[numthreads(8,8,1)]
void csCloudNear(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) { // One layer of the dispatch is one tile.
    int set=tiles.size.z; // The boxes around the camera, then the storms.
    bool boxed=set<int(cloud.eye.w);
    float4 tile=tiles.tiles[id.z];
    float2 storm=(float2(tile.xy)+.5)/cloud.eye.z*2.;
    float wide=boxed ? cloud.near[set].z : 2.*cloudStormPlace(int(storm.x)+2*int(storm.y)).z, most=boxed ? cloud.near[set].w : 1.;
    float step=wide/cloud.eye.z, near=min(.35,most+.03); // Puffs farther away than the map can tell do not matter.
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(cloud.eye.z);
    cloudCollect(member,tile.zw+(float2(group.xy)*8.+4.)*step,4.*step,near,1.3,true);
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
            float crest=.35*saturate(2.*sheet.y/cloud.sheet.z), beyond=smoothstep(.05,.2,g);
            g-=lerp(beyond<1.?cloudLobes(at3,crest)*smoothstep(.3,.8,(y-low)/max(.05,sheet.y)):0.,.35*crest,beyond);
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

float4 cloudFarColumn(float2 air) {
    float low=cloud.heaps.y+cloudFloor(air)+cloudStormFloor(air);
    float4 h=cloudHeapsColumn(air); float3 s=cloudSheet(air);
    // Inside, z holds how level the top is instead of a distance. Both are zero on the outline.
    float4 o=float4(low,max(low,h.x),h.y>0.?h.y:-h.z*h.z/6.,h.w);
    if(-s.y<h.y) { // The sheet is nearer.
        low=cloud.sheet.y+s.x;
        float top=low+max(0.,s.y);
        top+=cloudLobes(float3(air.x,top,air.y),.35*saturate(2.*s.y/cloud.sheet.z));
        float edge=s.y>0.?-min(1.,4.*s.y)/6.:-s.y;
        // A column holds one cloud. Of two with clear air between them it is the thicker one, or a pillar would join them.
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
    cloudCollect(member,tile.zw+(float2(group.xy)*8.+4.)*step,4.*step,.35,1.,false); // The storms have volumes of their own.
    cloudKeep(air,.35);
    float4 here=cloudFarColumn(air);
    here.z=clamp(here.z,-1.,1.);
    cloudFarOut.Store(uint3(at,uint(tiles.size.z)),here);
}
#endif
#if defined(HIGH)
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> cloudHighOut : register(u0);

// Distance from a column to the nearest whole cloud, up to `far`.
float cloudAlone(uint member,float2 middle,float half,float2 air,float far) {
    float corner=half*1.4143;
    if(member==0u) listedCount.store(0u);
    GroupMemoryBarrierWithGroupSync();
    if(cloud.heaps.x>0. || cloud.map.w>0.) [loop] for(uint i=0u;i<12u;++i) {
        int level; int2 cell; Heap h;
        if(!cloudPick(member+64u*i,middle,far+corner,level,cell)) break;
        if(!cloudHeap(level,cell,CLOUD_CELLS[level],h) || cloudFrom(h,middle)>far+corner) continue;
        uint n=listedCount.add(1u);
        if(n<LISTED) listed[n].head=float4(h.centre,h.radius,h.high);
    }
    GroupMemoryBarrierWithGroupSync();
    if(member==0u) listedAll=listedCount.load();
    GroupMemoryBarrierWithGroupSync();
    uint all=listedAll;
    [loop] for(int s=0;s<4;++s) {
        float4 a=cloud.storms[2*s];
        Heap h=(Heap)0; h.centre=a.xy; h.radius=a.z; h.high=cloud.storms[2*s+1].x;
        if(a.z>0.) far=min(far,cloudFrom(h,air));
    }
    if(all>LISTED) return 0.; // Too crowded to know. The march then takes short steps.
    [loop] for(uint k=0u;k<LISTED;++k) {
        if(k>=all) break;
        Heap h=(Heap)0; h.centre=listed[k].head.xy; h.radius=listed[k].head.z; h.high=listed[k].head.w;
        far=min(far,cloudFrom(h,air));
    }
    return far;
}
[numthreads(8,8,1)]
void csCloudHigh(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) {
    float4 tile=tiles.tiles[id.z];
    float step=cloud.highPlace.z/cloud.highPlace.w;
    float2 air=tile.zw+(float2(id.xy)+.5)*step;
    uint2 at=(uint2(tile.xy)+id.xy)%uint(cloud.highPlace.w);
    float wet=0., alone=cloudAlone(member,tile.zw+(float2(group.xy)*8.+4.)*step,4.*step,air,2.);
    float3 sheet=cloudSheet(air);
    if(cloud.sheet.x>0.) alone=min(alone,sheet.y>0.?0.:min(.8,-sheet.y));
    // The thick parts rain: of a sheet, and of the largest heaps.
    if(cloud.rain.x>0. && sheet.y>0.) wet=cloud.rain.x*smoothstep(.45,.8,sheet.y/cloud.sheet.z);
    wet=max(wet,cloudStormRain(air));
    if(cloud.weave.z>0. && wet>.1) alone=0.;
    cloudHighOut.Store(at,float4(cloudAnvils(air),sheet.y>0.?0.:1.,max(0.,alone-CLOUD_FRINGE-.75*step),wet));
}
#endif
#endif
