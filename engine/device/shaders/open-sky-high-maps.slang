// The maps of the high clouds. Each repeats without a seam and is renewed part by part over a few seconds, so that
// clouds change their form while they drift.
//   csHighSeed    where ice forms, in four sizes
//   csHighStrands fine noise drawn out along the wind, the hair of the trails
//   csHighFibres  the trails that ice draws while it falls through wind that changes with height
//   csHighCells   the cells and rows of the middle layer
//   csHighWide    where over hundreds of kilometres there are clouds at all
#include "open-sky.slang"
#include "open-sky-high.slang"

[[vk::binding(1,0)]] ConstantBuffer<HighFrame> high : register(b1);
[[vk::binding(2,0)]] SamplerState wrap : register(s0);

uint3 mixBits(uint3 v) { // After Jarzynski and Olano, Hash Functions for GPU Rendering, 2020.
    v=v*1664525u+1013904223u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    v^=v>>16u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return v;
}
float3 random3(int2 cell,int period,uint seed) {
    int2 p=((cell%period)+period)%period;
    return float3(mixBits(uint3(uint(p.x),uint(p.y),seed))>>8u)/16777216.;
}
// Smooth noise around 0 that repeats after `period` cells and changes as `t` runs.
float wave(float2 p,int period,uint seed,float t) {
    float2 i=floor(p), f=p-i, u=f*f*f*(f*(f*6.-15.)+10.);
    float v[4];
    [unroll] for(int k=0;k<4;++k) {
        int2 o=int2(k&1,k>>1);
        float3 r=random3(int2(i)+o,period,seed);
        float a=2.*SKY_PI*(r.x+t*(r.y-.5));
        v[k]=dot(float2(cos(a),sin(a)),f-float2(o));
    }
    return 1.41*lerp(lerp(v[0],v[1],u.x),lerp(v[2],v[3],u.x),u.y);
}
float waves(float2 p,int period,uint seed,float t,int octaves,float gain=.5) {
    float a=1., sum=0.;
    [loop] for(int i=0;i<octaves;++i) { sum+=a*wave(p,period,seed+uint(i)*17u,t); p*=2.; period*=2; a*=gain; t*=1.5; }
    return sum;
}
// Places that turn round, for a flow without sources.
float2 swirl(float2 p,int period,uint seed,float t) {
    float e=.02;
    return float2(wave(p+float2(0,e),period,seed,t)-wave(p-float2(0,e),period,seed,t),
        wave(p-float2(e,0),period,seed,t)-wave(p+float2(e,0),period,seed,t))/(2.*e);
}
// Bumps at scattered places. Each lives for a while and comes back elsewhere. `few`: share of the cells that have one.
float bumps(float2 p,int period,uint seed,float t,float few) {
    float2 i=floor(p), f=p-i;
    float most=0.;
    [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        int2 cell=int2(i)+int2(x,y);
        float3 life=random3(cell,period,seed);
        float age=t*(.7+.6*life.y)+life.x, turn=floor(age); age-=turn;
        float3 r=random3(cell,period,seed+101u+uint(int(turn))*7u);
        if(r.z>few) continue;
        float2 d=f-float2(x,y)-r.xy;
        float size=lerp(.35,1.,life.z*life.z), v=saturate(1.-dot(d,d)/(size*size));
        // Few are dense and many hardly show.
        float dense=.12+.88*pow(frac(life.y*7.31+r.z*3.7),2.5);
        most=max(most,v*v*dense*smoothstep(0.,.3,age)*(1.-smoothstep(.6,1.,age)));
    }
    return most;
}

// The direction in which trails run at a place, stored as an angle from that of the whole layer.
static const float FAN=1.2; // Radians to each side that the map can hold.
float2 turned(float2 v,float a) { return float2(v.x*cos(a)-v.y*sin(a),v.x*sin(a)+v.y*cos(a)); }

#ifdef SEED
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> seedOut : register(u0);
[numthreads(8,8,1)]
void csHighSeed(uint3 id:SV_DispatchThreadID) {
    uint2 size;
    seedOut.GetDimensions(size.x,size.y);
    uint2 at=uint2(high.bake.xy)+id.xy;
    if(any(at>=size)) return;
    float2 u=(at+.5)/size; float t=high.bake.w/900.;
    // Weather of some tens of kilometres decides where ice forms at all.
    float2 bend=float2(wave(u*5.,5,11u,t),wave(u*5.,5,12u,t));
    float region=smoothstep(-.1,.55,waves(u*3.+bend*.25,3,1u,t*.5,3));
    float2 rough=float2(waves(u*40.,40,21u,t,4),waves(u*40.,40,22u,t,4));
    // Heads: few large ones made of turrets, more small ones around them.
    float large=bumps(u*9.+bend*.3+rough*.2,9,2u,t,.7), small=bumps(u*27.+rough*.6,27,3u,t*1.3,.5);
    float tufts=high.iceLook.y, turrets=saturate(.5+.9*waves(u*44.+rough*.7,44,4u,t*2.,5));
    float r=large*lerp(.45+.35*turrets,1.4*turrets*turrets,tufts)*lerp(.25,1.,region);
    float g=small*(.05+.95*region)*(.3+.7*turrets);
    float turn=.6*wave(u*3.,3,31u,t*.4)+.2*wave(u*7.,7,32u,t*.6)+.03*wave(u*19.,19,33u,t);
    seedOut.Store(at,float4(sqrt(r),sqrt(g),saturate(.5+.5*turn/FAN),saturate(.5+.36*waves(u*70.+rough*.4,70,5u,t*2.,5,.8))));
}
#endif

#ifdef STRANDS
// Fine noise drawn out along the trails, in two widths: the hair that they are made of. Twice, first over a short
// way in small steps and then over a long one, so that no step shows.
[[vk::binding(3,0)]] Texture2D<float4> seed : register(t0);
#if STRANDS==2
[[vk::binding(4,0)]] Texture2D<float4> hair : register(t1);
#endif
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> strandsOut : register(u0);
[numthreads(8,8,1)]
void csHighStrands(uint3 id:SV_DispatchThreadID) {
    uint2 size;
    strandsOut.GetDimensions(size.x,size.y);
    uint2 at=uint2(high.bake.xy)+id.xy;
    if(any(at>=size)) return;
    float2 u=(at+.5)/size; float3 sum=0; float all=0;
#if STRANDS==2
    const int steps=48; const float way=7.;
#else
    const int steps=24; const float way=.5;
#endif
    [unroll] for(int side=-1;side<=1;side+=2) {
        float2 p=u;
        [loop] for(int i=0;i<steps;++i) {
            float q=(i+.5)/steps, w=1.-q*q;
            float2 along=turned(high.iceWind.zw,(seed.SampleLevel(wrap,p,2.).b*2.-1.)*FAN);
            p+=side*along*(way/HIGH_TILE/steps);
#if STRANDS==2
            sum+=hair.SampleLevel(wrap,p,0.).rgb*w;
#else
            sum.rg+=float2(seed.SampleLevel(wrap,p,0.).a,seed.SampleLevel(wrap,p*3.+.37,1.).a)*w;
#endif
            all+=w;
        }
    }
    // The mean of many grains lies close to one half. Spread it again.
#if STRANDS==2
    float3 v=saturate(.5+(sum/all-.5)*float3(2.6,2.6,1.9));
#else
    float3 v=saturate(.5+(sum/all-.5)*float3(1.5,1.6,0.));
    v.b=saturate(.5+.7*waves(u*26.,26,6u,high.bake.w/900.,3)); // Bundles, in which strands lie closer.
#endif
    strandsOut.Store(at,float4(v,1));
}
#endif

#ifdef FIBRES
[[vk::binding(3,0)]] Texture2D<float4> seed : register(t0);
[[vk::binding(4,0)]] Texture2D<float4> strands : register(t1);
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> fibresOut : register(u0);
[numthreads(8,8,1)]
void csHighFibres(uint3 id:SV_DispatchThreadID) {
    uint2 size;
    fibresOut.GetDimensions(size.x,size.y);
    uint2 at=uint2(high.bake.xy)+id.xy;
    if(any(at>=size)) return;
    float2 u=(at+.5)/size; float t=high.bake.w/900.;
    float length=high.iceLook.x*(1.+.7*wave(u*4.,4,33u,t))/HIGH_TILE;
    float4 sheets=0;
    // Up the trail, from this place to where its ice formed. Ice falls through ever slower wind, so the trail is steep
    // at first and flat at its end.
    const int steps=96;
    float2 p=u; float last=0.;
    [loop] for(int i=0;i<steps;++i) {
        float q=(i+.5)/steps, gone=pow(q,1.7);              // How far the ice has fallen, and drifted, 0 to 1.
        float2 along=turned(high.iceWind.zw,(seed.SampleLevel(wrap,p,2.).b*2.-1.)*FAN+.7*(q-.5));
        p-=along*(gone-last)*length; last=gone;
        float4 v=seed.SampleLevel(wrap,p,3.*sqrt(q)); v.rg*=v.rg;
        float hair=strands.SampleLevel(wrap,p,0.).r;
        // What was much at the start lasts longest, so a trail thins out in points and has no edge.
        float2 left=max(0.,v.rg*(.3+1.4*hair)-float2(.3,.28)*q*q);
        left*=left/(left+.05);
        sheets[min(int(q*HIGH_SHEETS),HIGH_SHEETS-1)]+=(left.x*2.8+left.y*1.2)*(1.-.5*q)*HIGH_SHEETS/steps;
    }
    // Each strand has its own strength: most are faint, some are bright, and no two lie equally far apart. The less
    // ice there is and the farther it fell, the more of it hangs in single strands.
    float3 h=strands.SampleLevel(wrap,u,0.).rgb*2.-1.;
    float region=smoothstep(-.3,.9,waves(u*4.,4,36u,t*.5,4)), haze=.09*region*region*exp(1.6*h.z);
    [unroll] for(int s=0;s<HIGH_SHEETS;++s) {
        float thick=smoothstep(.1,1.3,sheets[s]), pull=lerp(1.,.5,thick)*(.8+.15*s);
        float strand=dot(h,float3(1.8,2.1,1.6));
        sheets[s]=sheets[s]*exp(pull*strand-pull*pull*.9)+(s==1 || s==2 ? haze*exp(.55*(h.x*1.5+h.y*2.4)-.2) : 0.);
    }
    fibresOut.Store(at,sqrt(saturate(sheets*2.2/HIGH_MOST)));
}
#endif

#ifdef CELLS
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> cellsOut : register(u0);
// Distances to the nearest and the second nearest of the points of a grid that was shaken. z: a number of the nearest.
float3 nearest(float2 p,int period,uint seed,float t,float shake) {
    float2 i=floor(p), f=p-i; float3 best=float3(9,9,0);
    [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        float3 r=random3(int2(i)+int2(x,y),period,seed);
        float a=2.*SKY_PI*(r.x+t*(r.z-.5)); float2 d=f-float2(x,y)-.5-shake*sqrt(r.y)*float2(cos(a),sin(a));
        float e=length(d);
        if(e<best.x) best=float3(e,best.x,r.z); else best.y=min(best.y,e);
    }
    return best;
}
[numthreads(8,8,1)]
void csHighCells(uint3 id:SV_DispatchThreadID) {
    uint2 size;
    cellsOut.GetDimensions(size.x,size.y);
    uint2 at=uint2(high.bake.xy)+id.xy;
    if(any(at>=size)) return;
    float2 u=(at+.5)/size; float t=high.bake.w/500.;
    const int N=32; // Cells along one side of the map.
    float2 bend=float2(waves(u*6.,6,61u,t*.5,3),waves(u*6.,6,62u,t*.5,3));
    float2 rough=float2(waves(u*90.,90,63u,t*2.,3),waves(u*90.,90,64u,t*2.,3));
    // Cells: air rises in the middle of each and sinks in the lanes between. Their size differs from patch to patch.
    float2 p=u*N+bend*.9+rough*.22;
    float mix=smoothstep(-.25,.35,wave(u*6.,6,72u,t*.5));
    float3 c=nearest(p,N,65u,t,.44), d=nearest(u*(2*N)+bend*1.8+rough*.35,2*N,66u,t*1.5,.45);
    float2 lane=saturate((float2(c.y,d.y)-float2(c.x,d.x))*float2(1.3,1.5)), near=float2(c.x,d.x);
    float2 dome=saturate(1.05-1.1*near*near-.4*near)*sqrt(lane)*(.55+.75*float2(c.z,d.z)*float2(c.z,d.z));
    float cell=lerp(dome.x*(.78+.4*dome.y),max(dome.y*.8,dome.x*.55),mix);
    // Rows: waves that run through the layer, with forks where they meet, broken along their crests.
    float phase=u.x*24.+bend.x*1.15+.35*wave(u*13.,13,67u,t)+rough.x*.10;
    float crest=.5+.5*cos(2.*SKY_PI*phase);
    float across=u.y*20.+bend.y*1.6+1.2*wave(u*9.,9,68u,t)+rough.y*.12;
    float beads=.5+.5*cos(2.*SKY_PI*(across+.5*floor(phase+.5)));
    float row=pow(crest,1.3)*(.55+.45*beads*smoothstep(-.4,.4,wave(u*7.,7,69u,t)));
    // Small lumps, which eat the edges and leave the middle whole.
    float lumps=.5+.62*waves(u*96.+rough*.5,96,70u,t*3.,5);
    float2 body=float2(cell,row);
    float thin=saturate(.5+.6*waves(u*5.+bend*.2,5,71u,t*.5,4)); // Patches of the layer that thin out.
    cellsOut.Store(at,float4(body,saturate(lumps),thin));
}
#endif

#ifdef WIDE
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> wideOut : register(u0);
// Spreads noise so that every value is as frequent as any other. A share of cover is then a share of the sky.
float even(float v) { return .5+.5*tanh(v*1.9); }
[numthreads(8,8,1)]
void csHighWide(uint3 id:SV_DispatchThreadID) {
    uint2 size;
    wideOut.GetDimensions(size.x,size.y);
    uint2 at=uint2(high.bake.xy)+id.xy;
    if(any(at>=size)) return;
    float2 u=(at+.5)/size; float t=high.bake.w/3600.;
    float2 bend=float2(wave(u*5.,5,81u,t),wave(u*5.,5,82u,t));
    float ice=waves(u*6.+bend*.35,6,83u,t,6), middle=waves(u*8.+bend.yx*.35,8,84u,t,6);
    float2 push=float2(waves(u*30.,30,85u,t,2),waves(u*30.,30,86u,t,2));
    wideOut.Store(at,saturate(float4(even(ice),even(middle),.5+.5*push)));
}
#endif

#ifdef MIPS
// The next smaller picture of a map, for the same part.
[[vk::binding(3,0)]] Texture2D<float4> finer : register(t0);
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> coarser : register(u0);
[numthreads(8,8,1)]
void csHighMips(uint3 id:SV_DispatchThreadID) {
    uint2 size;
    coarser.GetDimensions(size.x,size.y);
    uint2 at=uint2(high.bake.xy)+id.xy;
    if(any(at>=size)) return;
    float4 sum=0; // The maps hold square roots. The mean is that of what they stand for.
    [unroll] for(int k=0;k<4;++k) { float4 v=finer.Load(int3(int2(at)*2+int2(k&1,k>>1),0)); sum+=v*v; }
    coarser.Store(at,sqrt(sum*.25));
}
#endif
