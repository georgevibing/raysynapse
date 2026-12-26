// Rain and snow around the camera. Matches DropFrame in engine/device/weather.hpp. See docs/weather.md.
//   csBehind  averages the picture into a few cells, for the light that shines through a drop
//   csDrops   works out where every drop is now and was when the shutter opened, and how it is lit
//   vsDrop, psDrop  draw each one as the streak that it leaves while the shutter is open
// A drop belongs to a stream: drops of one size that fall one above the other through a box that repeats. Everything is a
// function of time, so nothing is stored, and the drops stay where they are in the world while the camera moves.
#include "weather-wind.slang"

#define DROP_LEVELS 4
static const uint DROP_ACROSS=16u, DROP_DOWN=9u; // Cells of csBehind.
static const float DROP_PERIOD=60.;              // Seconds after which the streams repeat.

struct DropFrame {
    float4 eye;             // World. w: metres that a pixel covers at a distance of one metre.
    float4 right, up, forward; // Unit axes. w: tangent of half the view across and up, seconds of the shutter.
    float4 pastEye;         // w: share of the last frame's time that the shutter is open.
    float4 pastRight, pastUp, pastForward;
    float4 screen;          // Pixels, and one over them.
    float4 air;             // Drift of the air in metres, wrapped at 2400, and the wind in metres a second.
    float4 clock;           // Seconds, wrapped at DROP_PERIOD, gustiness, brightness, seconds between frames.
    float4 rain;            // Extinction per metre, share of the drops, one over the slope of their sizes in metres, 0.
    float4 snow;            // Extinction per metre, share of the flakes, metres across, metres a second.
    float4 splash;          // Splashes, the first one, metres of their square, 1 with a map of shelter.
    float4 levels[2*DROP_LEVELS]; // Metres of the box, drops in it, the first one, 0. Then the metres at which they come and go.
    float4 around[4];       // Light from all around as a mean and one slope for each axis.
    float4 ambient;         // Light that comes from everywhere alike, exposed. w: scale that exposes `around`.
};
[[vk::binding(20,0)]] ConstantBuffer<DropFrame> drops : register(b2);

// One streak as it is drawn, in the space of the camera.
struct Drop {
    float3 middle; // z is the distance along the view.
    uint size;     // Half its width in metres and the age of a splash in seconds, as two halves.
    float3 along;  // Half of its way while the shutter is open.
    float hides;   // Share of what is behind it that its middle hides. 0 draws nothing.
    float3 light;  // Exposed radiance.
    uint kind;     // Seed in 16 bits, then whether it is a splash.
};

#if defined(DROPS_COMPUTE)
[[vk::binding(21,0)]] RWStructuredBuffer<Drop> dropsOut : register(u0);
[[vk::binding(22,0)]] StructuredBuffer<float4> behind : register(t9);

float3 dropRandom(uint a,uint b) {
    uint x=windMix(a*0x9e3779b9u+b*0x85ebca6bu+0x2545f491u), y=windMix(x+0x3c6ef372u);
    return float3(x&0xffffu,x>>16u,y&0xffffu)*(1./65536.);
}
float dropWrap(float v,float size) { return v-size*floor(v/size+.5); } // Into [-size/2, size/2).

float3 dropSeen(float3 p,float3 eye,float3 x,float3 y,float3 z) { p-=eye; return float3(dot(p,x),dot(p,y),dot(p,z)); }

// The mean light that comes from behind a place in the picture.
float3 dropBehind(float2 uv) {
    float2 q=clamp(uv*float2(DROP_ACROSS,DROP_DOWN)-.5,0.,float2(DROP_ACROSS,DROP_DOWN)-1.);
    uint2 a=uint2(q), b=min(a+1u,uint2(DROP_ACROSS,DROP_DOWN)-1u);
    float2 f=q-float2(a);
    return lerp(lerp(behind[a.x+DROP_ACROSS*a.y].rgb,behind[b.x+DROP_ACROSS*a.y].rgb,f.x),
                lerp(behind[a.x+DROP_ACROSS*b.y].rgb,behind[b.x+DROP_ACROSS*b.y].rgb,f.x),f.y);
}

// The light of a drop or a flake, exposed. `seen` is its place in the space of the camera.
float3 dropLight(float3 p,float3 seen,bool flake) {
    float2 uv=float2(.5+.5*seen.x/(seen.z*drops.right.w),.5-.5*seen.y/(seen.z*drops.up.w));
    float3 way=normalize(p-drops.eye.xyz), around=dropBehind(uv), light;
    // A drop gathers the light of nearly the whole half of the world behind it, a flake that of all around it.
    if(flake) light=.225*(around+dropAround(-way))+.45*dropAround(float3(0,1,0));
    else light=.47*(around+dropAround(way));
    light+=dropLights(p,way,uv*drops.screen.xy,seen.z,flake?.5:.75);
    return min(light*drops.clock.z,60000.);
}

static const float SPLASH_LIFE=.2; // Seconds. A site rests for as long, so that splashes do not beat in time.

// Where a drop hits something open to the sky, its spray jumps up for a fifth of a second.
void splash(uint slot,uint site) {
    float3 own=dropRandom(site,0xfffdu);
    float size=drops.splash.z, beats=round(DROP_PERIOD/(SPLASH_LIFE*(1.6+.8*own.x)));
    float beat=drops.clock.x*(beats/DROP_PERIOD)+own.y, turn=floor(beat);
    float age=(beat-turn)*DROP_PERIOD/beats;
    if(age>=SPLASH_LIFE) return;
    float3 place=dropRandom(site+0x50000u,uint(turn-beats*floor(turn/beats)));
    float2 centre=drops.eye.xz+drops.forward.xz*(.35*size);
    float3 p=dropGround(centre+float2(dropWrap(place.x*size-centre.x,size),dropWrap(place.y*size-centre.y,size)));
    float3 seen=dropSeen(p,drops.eye.xyz,drops.right.xyz,drops.up.xyz,drops.forward.xyz);
    float far=length(seen), share=smoothstep(.4,1.,far)*(1.-smoothstep(.35*size,.5*size,far));
    if(share<=0. || seen.z<.2 || abs(seen.x)>seen.z*drops.right.w+.1 || abs(seen.y)>seen.z*drops.up.w+.1) return;
    Drop drop;
    float tall=.035+.045*own.z;
    drop.middle=seen;
    drop.along=float3(drops.right.y,drops.up.y,drops.forward.y)*tall; // Straight up in the world.
    drop.hides=share;
    drop.size=f32tof16(.05)|(f32tof16(age)<<16u);
    drop.light=dropLight(p,seen,false);
    drop.kind=(windMix(site*31u+uint(turn))>>16u)|(1u<<16u);
    dropsOut[slot]=drop;
}

[numthreads(64,1,1)]
void csDrops(uint3 id:SV_DispatchThreadID) {
    uint level=0u;
    [loop] while(level+1u<DROP_LEVELS && id.x>=uint(drops.levels[2u*level+2u].z)) ++level;
    float4 box=drops.levels[2u*level], fades=drops.levels[2u*level+1u];
    uint index=id.x-uint(box.z);
    Drop drop;
    drop.middle=drop.along=drop.light=0.;
    drop.hides=0.;
    drop.size=drop.kind=0u;
    dropsOut[id.x]=drop;
    if(float(id.x)>=drops.splash.y) {
        uint site=id.x-uint(drops.splash.y);
        if(float(site)<drops.splash.x) splash(id.x,site);
        return;
    }
    if(float(index)>=box.y) return;

    // What stays for the whole stream: its place in the shuffle, its size and its speed.
    uint stream=index+level*0x10000u;
    float3 own=dropRandom(stream,0xffffu), sizes=dropRandom(stream,0xfffeu);
    bool flake=own.x<drops.snow.y;
    float width, fall;
    if(flake) {
        width=drops.snow.z*(.45+1.1*sizes.x*sizes.y+.5*sizes.z);
        fall=drops.snow.w*(.75+.5*sizes.y);
    } else {
        // What a drop hides grows with its area, so these are drawn from the area that each size hides.
        width=clamp(-log(max(1e-7,(1.-sizes.x)*(1.-sizes.y)*(1.-sizes.z)))*drops.rain.z,.0007,.006);
        fall=max(1.,9.65-10.3*exp(-600.*width));
    }
    // Whole boxes in a period, so that the time can wrap.
    float turns=max(1.,round(fall*DROP_PERIOD/box.x));
    fall=turns*box.x/DROP_PERIOD;

    // The box lies ahead of the camera. Falling through its floor makes another drop of the stream.
    float3 centre=drops.eye.xyz+drops.forward.xyz*(.35*box.x);
    float y=own.y*box.x-fall*drops.clock.x;
    float below=floor((y-centre.y)/box.x+.5);
    y-=below*box.x;
    uint turn=uint(below-turns*floor(below/turns));
    float3 place=dropRandom(stream,turn);
    float2 xz=centre.xz+float2(dropWrap(place.x*box.x+drops.air.x-centre.x,box.x),dropWrap(place.y*box.x+drops.air.y-centre.z,box.x));
    // A drop goes with its gust, and the gusts go with the air. So its speed is constant and its way a straight line.
    float2 wind=windAt(xz,drops.air.xy,drops.air.zw,drops.clock.y);
    float3 speed=float3(wind.x,-fall,wind.y);
    xz+=(wind-drops.air.zw)*((drops.eye.y-y)/fall);
    float3 now=float3(xz.x,y,xz.y), then=now-speed*drops.forward.w;
    if(flake) {
        // Eddies carry it in slow loops, and it swings as it falls. Whole turns in a period.
        float2 t=(6.2831853/DROP_PERIOD)*(drops.clock.x-float2(0.,drops.forward.w));
        float3 slow=floor(6.+16.*sizes), quick=floor(60.+110.*sizes.zxy), phase=6.2831853*place.zxy;
        float swing=1.5*width;
        float3 loop=(.12+.25*own.z+.02*length(drops.air.zw))*float3(1.,.45,1.);
        now+=loop*sin(slow*t.x+phase)+swing*sin(quick*t.x+phase.yzx);
        then+=loop*sin(slow*t.y+phase)+swing*sin(quick*t.y+phase.yzx);
    }

    // The camera moves too while the shutter is open.
    float past=drops.pastEye.w;
    float3 a=dropSeen(now,drops.eye.xyz,drops.right.xyz,drops.up.xyz,drops.forward.xyz);
    float3 b=dropSeen(then,lerp(drops.eye.xyz,drops.pastEye.xyz,past),lerp(drops.right.xyz,drops.pastRight.xyz,past),
                      lerp(drops.up.xyz,drops.pastUp.xyz,past),lerp(drops.forward.xyz,drops.pastForward.xyz,past));
    float3 middle=.5*(a+b), along=.5*(a-b);
    float far=length(middle);
    float share=smoothstep(fades.x,fades.y,far)*(1.-smoothstep(fades.z,fades.w,far));
    float reach=length(along)+width;
    if(share<=0. || middle.z-abs(along.z)<.08 || abs(middle.x)>middle.z*drops.right.w+reach || abs(middle.y)>middle.z*drops.up.w+reach) return;
    float3 mean=.5*(now+then);
    share*=dropOpen(mean);
    if(share<=0.) return;

    // What it hides: its part of all that hides light in the box, spread over the streak.
    float3 ray=middle/far;
    float run=length(along-ray*dot(along,ray));
    float hides=(flake?drops.snow.x/max(1e-4,drops.snow.y):drops.rain.x/max(1e-4,1.-drops.snow.y))*box.x*box.x*box.x/box.y;
    hides*=share*(.6+.8*own.z)/2.1333;
    float wide=max(.5*width,(flake?.8:.9)*drops.eye.w*middle.z);
    // The lens is sharp a few metres away. What is nearer covers the width of its opening too, thinly.
    float blur=.0022*saturate(1.-.16*far);
    wide=sqrt(wide*wide+blur*blur);
    // Where one stands for many it grows, so that it never hides all of what is behind it.
    wide=max(wide,1.0204*(sqrt(run*run+1.96*hides/(flake?.85:.7))-run));
    drop.middle=middle;
    drop.along=along;
    drop.hides=hides/(wide*(run+.49*wide)); // Over the area of a bar with round ends.
    drop.size=f32tof16(wide);
    drop.light=dropLight(mean,middle,flake);
    drop.kind=windMix(stream*31u+turn)>>16u;
    dropsOut[id.x]=drop;
}

#elif defined(DROPS_BEHIND)
[[vk::binding(23,0)]] Texture2D<float4> scenePicture : register(t10);
[[vk::binding(21,0)]] RWStructuredBuffer<float4> behindOut : register(u0);

// Each cell takes 64 places of the picture around it. A lamp in the picture lights the drops by itself, so here it counts
// for no more than a few times its surroundings.
[numthreads(1,1,1)]
void csBehind(uint3 id:SV_DispatchThreadID) {
    float3 sum=0;
    float weight=0.;
    [loop] for(uint i=0u;i<64u;++i) {
        float2 o=(float2(i%8u,i/8u)-3.5)*.42;
        float2 uv=(float2(id.xy)+.5+o)/float2(DROP_ACROSS,DROP_DOWN);
        if(any(uv<=0.) || any(uv>=1.)) continue;
        float3 c=scenePicture.Load(int3(uv*drops.screen.xy,0)).rgb;
        float w=exp(-.35*dot(o,o))/(1.+.5*max(c.r,max(c.g,c.b)));
        sum+=c*w;
        weight+=w;
    }
    behindOut[id.x+DROP_ACROSS*id.y]=float4(sum/max(1e-6,weight),0.);
}

#elif defined(DROPS_DRAW)
[[vk::binding(21,0)]] StructuredBuffer<Drop> dropsIn : register(t9);
[[vk::binding(23,0)]] Texture2D<float4> scenePicture : register(t10); // Its w: distance along the view, 0 for the sky.

struct DropVertex {
    float4 position:SV_Position;
    float2 place:PLACE;                 // Metres across and along, from the middle.
    nointerpolation float4 light:LIGHT; // w: what it hides at its middle.
    nointerpolation float4 shape:SHAPE; // Half its width and way, age of a splash, distance along the view.
    nointerpolation uint kind:KIND;
};
DropVertex vsDrop(uint corner:SV_VertexID,uint id:SV_InstanceID) {
    DropVertex o;
    Drop d=dropsIn[id];
    o.position=float4(2,2,2,1);
    o.place=0; o.light=0; o.shape=0; o.kind=0u;
    if(d.hides<=0.) return o;
    float3 ray=normalize(d.middle), along=d.along-ray*dot(d.along,ray);
    float run=length(along), wide=f16tof32(d.size);
    float3 v=run>1e-5?along/run:normalize(cross(ray,float3(1,0,0))), u=cross(ray,v);
    o.place=float2(wide,run+wide)*float2((corner&1u)!=0u?1.:-1.,(corner&2u)!=0u?1.:-1.);
    float3 p=d.middle+u*o.place.x+v*o.place.y;
    if((d.kind>>16u)!=0u) { p+=v*run; o.place.y+=run; } // A splash stands on its place.
    o.position=float4(p.x/drops.right.w,p.y/drops.up.w,.5*p.z,p.z);
    o.light=float4(d.light,d.hides);
    o.shape=float4(wide,run,f16tof32(d.size>>16u),d.middle.z);
    o.kind=d.kind;
    return o;
}
float4 psDrop(DropVertex i):SV_Target0 {
    float behind=scenePicture.Load(int3(i.position.xy,0)).w;
    float clear=behind>0.?saturate(8.*(behind-i.shape.w)):1.;
    if(clear<=0.) discard;
    float hides=0.;
    [branch] if((i.kind>>16u)!=0u) {
        // A handful of droplets on their way up and down again.
        float t=i.shape.z, wide=max(.0016,.8*drops.eye.w*i.shape.w), part=saturate(.0016/wide);
        // First a thin crown opens.
        float2 crown=float2(.007+.25*t,.004+.35*t*saturate(1.-t*12.)), at=float2(abs(i.place.x),i.place.y);
        float2 rim=saturate((crown+wide-at)/(2.*wide));
        hides+=.35*saturate(1.-t*13.)*rim.x*rim.y*saturate(at.y/wide+1.)*(.4+.6*saturate(at.x/crown.x));
        [loop] for(uint k=0u;k<7u;++k) {
            uint h=windMix((i.kind&0xffffu)*16u+k);
            float2 v=float2((float(h&255u)*(1./255.)-.5)*.7,.3+float((h>>8u)&255u)*(.75/255.));
            float2 p=float2(v.x*t,v.y*t-4.9*t*t), step0=float2(v.x,v.y-9.8*t)*(.5*drops.forward.w), d=i.place-p;
            if(p.y<0.) continue;
            d-=step0*clamp(dot(d,step0)/max(1e-9,dot(step0,step0)),-1.,1.);
            float r=saturate(1.-dot(d,d)/(wide*wide));
            hides+=r*r*(.5+float(h>>24u)*(.5/255.));
        }
        hides=saturate(3.*hides*part*i.light.w*clear);
        return float4(i.light.rgb*hides,hides);
    }
    float2 q=float2(i.place.x,max(0.,abs(i.place.y)-i.shape.y))/i.shape.x;
    float r=saturate(1.-dot(q,q));
    hides=min(1.,r*r*i.light.w*clear);
    return float4(i.light.rgb*hides,hides);
}
#endif
