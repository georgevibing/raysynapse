// The maps of the high clouds. Each repeats without a seam. They are made once, part by part. Afterwards clouds change
// their form because their sheets and the large-scale cover move relative to one another.
//   csHighSeed    where ice forms, in large and small heads, the bend of the trails, and noise for the strands
//   csHighStrands fine noise drawn out along the wind, the hair of the trails
//   csHighFibres  the trails that ice draws while it falls through wind that changes with height
//   csHighCells   the cells and rows of the middle layer
//   csHighWide    cover over hundreds of kilometres
#include "open-sky.slang"
#include "open-sky-high.slang"

[[vk::binding(1,0)]] ConstantBuffer<HighFrame> high : register(b1);
[[vk::binding(2,0)]] SamplerState wrap : register(s1);

uint3 mixBits(uint3 v) { // After Jarzynski and Olano, Hash Functions for GPU Rendering, 2020.
    v=v*1664525u+1013904223u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    v^=v>>16u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return v;
}
float3 random3(int2 cell,int period,uint seed) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    // Keep the dividend non-negative when the flow crosses a map's edge.
    int2 rem=abs(cell)%period;
    int2 p=select(cell<0,select(rem==0,0,period-rem),rem);
#else
    int2 p=((cell%period)+period)%period;
#endif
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
// Curl of a smooth noise, for a flow without sources.
float2 swirl(float2 p,int period,uint seed,float t) {
    float e=.02;
    return float2(wave(p+float2(0,e),period,seed,t)-wave(p-float2(0,e),period,seed,t),
        wave(p-float2(e,0),period,seed,t)-wave(p+float2(e,0),period,seed,t))/(2.*e);
}
// Bumps at scattered places with a limited lifetime. `few`: share of the cells that have one.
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
        // Few are dense and most are faint.
        float dense=.12+.88*pow(frac(life.y*7.31+r.z*3.7),2.5);
        most=max(most,v*v*dense*smoothstep(0.,.3,age)*(1.-smoothstep(.6,1.,age)));
    }
    return most;
}

// Direction of the trails at a place, stored as an angle from that of the whole layer.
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
    float2 u=(at+.5)/size; float t=high.bake.w;
    // Variation over some tens of kilometres decides where ice forms.
    float2 bend=float2(wave(u*5.,5,11u,t),wave(u*5.,5,12u,t));
    float region=smoothstep(-.1,.55,waves(u*3.+bend*.25,3,1u,t*.5,3));
    float2 rough=float2(waves(u*40.,40,21u,t,4),waves(u*40.,40,22u,t,4));
    // Heads: few large ones made of turrets, more small ones around them.
    float large=bumps(u*9.+bend*.3+rough*.2,9,2u,t,.7), small=bumps(u*27.+rough*.6,27,3u,t*1.3,.5);
    float tufts=high.iceLook.y, turrets=saturate(.5+.9*waves(u*44.+rough*.7,44,4u,t*2.,5));
    float r=large*lerp(.45+.35*turrets,1.4*turrets*turrets,tufts)*lerp(.25,1.,region);
    float g=small*(.05+.95*region)*(.3+.7*turrets);
    // Trails bend over some kilometres, and diverge from the middle of their head.
    float turn=.6*wave(u*3.,3,31u,t*.4)+.34*wave(u*7.,7,32u,t*.6)+.1*wave(u*19.,19,33u,t);
    float2 across=float2(-high.iceWind.w,high.iceWind.z)*.012;
    turn+=.5*(bumps((u-across)*9.+bend*.3,9,2u,t,.7)-bumps((u+across)*9.+bend*.3,9,2u,t,.7));
    seedOut.Store(at,float4(sqrt(r),sqrt(g),saturate(.5+.5*turn/FAN),saturate(.5+.27*waves(u*40.+rough*.3,40,5u,t*2.,6,.78))));
}
#endif

#ifdef STRANDS
// Line integral convolution: noise drawn out along the trails, in two widths. Two passes, first over a short distance
// in small steps and then over a long one, which hides the steps.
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
    const int steps=48; const float way=5.;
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
    // The mean of many samples has a low variance. It is rescaled to the full range.
#if STRANDS==2
    float3 v=saturate(.5+(sum/all-.5)*float3(3.6,4.7,1.9));
#else
    float3 v=saturate(.5+(sum/all-float3(.5,.515,.5))*float3(3.,4.5,0.));
    v.b=saturate(.5+.75*waves(u*18.,18,6u,high.bake.w,4,.8)); // Bundles, from 3 km to 300 m wide.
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
    float2 u=(at+.5)/size; float t=high.bake.w;
    float length=high.iceLook.x*(1.+.7*wave(u*4.,4,33u,t))/HIGH_TILE;
    float4 sheets=0;
    // Trace the trail upward from this place to where its ice formed. The wind decreases with the height of fall, so
    // the trail is steep at first and flat at its end.
    const int steps=96;
    float2 p=u; float last=0.;
    [loop] for(int i=0;i<steps;++i) {
        float q=(i+.5)/steps, gone=pow(q,1.7);              // How far the ice has fallen, and drifted, 0 to 1.
        float2 along=turned(high.iceWind.zw,(seed.SampleLevel(wrap,p,2.).b*2.-1.)*FAN+.7*(q-.5));
        p-=along*(gone-last)*length; last=gone;
        float4 v=seed.SampleLevel(wrap,p,3.*sqrt(q)); v.rg*=v.rg;
        float3 hair=strands.SampleLevel(wrap,p,0.).rgb;
        // Dense ice lasts longest, and each bundle has its own length, so a trail ends in points without an edge.
        float way=q/lerp(.4,1.1,saturate(.75*hair.b+.35*hair.r)), end=saturate(2.-2.*way);
        float2 left=max(0.,v.rg*(.3+1.4*hair.r)-float2(.22,.24)*way*way)*end*end;
        left*=left/(left+.05);
        sheets[min(int(q*HIGH_SHEETS),HIGH_SHEETS-1)]+=(left.x*2.8+left.y*1.2)*(1.-.5*q)*HIGH_SHEETS/steps;
    }
    // Bundles of all widths have gaps between them. Fine strands show in some of them only, which avoids a combed look.
    // The less ice there is and the farther it fell, the more of it is in single strands.
    float3 h=strands.SampleLevel(wrap,u,0.).rgb*2.-1.;
    float2 fine=saturate(.5+1.3*float2(wave(u*13.,13,37u,t),wave(u*17.,17,38u,t)));
    float strand=2.1*h.z+lerp(.4,1.2,fine.x*fine.x)*h.x+1.3*fine.y*fine.y*h.y;
    // Thin strands between the trails, each with its own start and end.
    float2 bent=u+.03*float2(wave(u*6.,6,39u,t),wave(u*6.,6,40u,t));
    float region=smoothstep(-.1,1.1,waves(bent*4.,4,36u,t*.5,4)+.45*h.z+.25*h.x), haze=.16*region*region*exp(.7*strand-.6);
    [unroll] for(int s=0;s<HIGH_SHEETS;++s) {
        float thick=smoothstep(.1,1.3,sheets[s]), pull=lerp(1.,.5,thick)*(.8+.15*s);
        sheets[s]=sheets[s]*exp(pull*strand-pull*pull*.4)+(s==1 || s==2 ? haze : 0.);
    }
    fibresOut.Store(at,sqrt(saturate(sheets*2.7/HIGH_MOST)));
}
#endif

#ifdef CELLS
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> cellsOut : register(u0);
// Distances to the nearest and the second nearest point of a jittered grid. z: a number of the nearest. Stretched
// upwind, so a lump ends sharply there and frays on the lee side.
float3 nearest(float2 p,int period,uint seed,float t,float shake) {
    float2 i=floor(p), f=p-i; float3 best=float3(9,9,0);
    [loop] for(int y=-1;y<=1;++y) [loop] for(int x=-1;x<=1;++x) {
        float3 r=random3(int2(i)+int2(x,y),period,seed);
        float a=2.*SKY_PI*(r.x+t*(r.z-.5)); float2 d=f-float2(x,y)-.5-shake*sqrt(r.y)*float2(cos(a),sin(a));
        float e=length(d); e*=1.-.32*d.x/max(e,.05);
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
    float2 u=(at+.5)/size; float t=high.bake.w;
    const int N=32; // Cells along one side of the map.
    float2 bend=float2(waves(u*6.,6,61u,t*.5,3),waves(u*6.,6,62u,t*.5,3));
    float2 rough=float2(waves(u*90.,90,63u,t*2.,3),waves(u*90.,90,64u,t*2.,3));
    // Cells: rising air in the middle of each and sinking air between them. Two sizes, large and half as large.
    float2 p=u*N+bend*.9+rough*.22;
    float3 c=nearest(p,N,65u,t,.44), d=nearest(u*(2*N)+bend*1.8+rough*.35,2*N,66u,t*1.5,.45);
    float2 lane=saturate((float2(c.y,d.y)-float2(c.x,d.x))*float2(1.3,1.5)), near=float2(c.x,d.x);
    float2 dome=saturate(1.05-1.1*near*near-.4*near)*sqrt(lane)*(.5+.8*float2(c.z,d.z)*float2(c.z,d.z));
    float cell=dome.x*(.72+.5*dome.y);
    // Rows: waves that run through the layer, with forks where they meet, broken along their crests.
    float phase=u.x*24.+bend.x*1.15+.35*wave(u*13.,13,67u,t)+rough.x*.10;
    float crest=.5+.5*cos(2.*SKY_PI*phase);
    float across=u.y*20.+bend.y*1.6+1.2*wave(u*9.,9,68u,t)+rough.y*.12;
    float beads=.5+.5*cos(2.*SKY_PI*(across+.5*floor(phase+.5)));
    float row=pow(crest,1.3)*(.55+.45*beads*smoothstep(-.4,.4,wave(u*7.,7,69u,t)));
    // Small lumps, which erode the edges and keep the middle.
    float lumps=.5+.62*waves(u*96.+rough*.5,96,70u,t*3.,5);
    cellsOut.Store(at,float4(cell,row,saturate(lumps),dome.y));
}
#endif

#ifdef WIDE
[[vk::binding(8,0)]] [format("rgba8")] WTexture2D<float4> wideOut : register(u0);
// Equalizes the distribution of the noise, so that a share of cover is the same share of the sky.
float even(float v) { return .5+.5*tanh(v*1.9); }
[numthreads(8,8,1)]
void csHighWide(uint3 id:SV_DispatchThreadID) {
    uint2 size;
    wideOut.GetDimensions(size.x,size.y);
    uint2 at=uint2(high.bake.xy)+id.xy;
    if(any(at>=size)) return;
    float2 u=(at+.5)/size; float t=high.bake.w;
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
    float4 sum=0; // The maps hold square roots. The mean is taken of the squares.
    [unroll] for(int k=0;k<4;++k) { float4 v=finer.Load(int3(int2(at)*2+int2(k&1,k>>1),0)); sum+=v*v; }
    coarser.Store(at,sqrt(sum*.25));
}
#endif
