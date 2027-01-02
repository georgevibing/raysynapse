// Rain and snow around the camera. Matches DropFrame in raysynapse/device/weather.hpp. See docs/rain-and-snow.md.
//   csBehind  averages the picture into a few cells, for the light that is refracted through a drop
//   csDrops   computes the position of every drop now and when the shutter opened, and its light
//   vsDrop, psDrop  draw each one as the streak that it leaves while the shutter is open
//   csVeil  lights the shells below in a few cells
//   vsVeil, psVeil  draw what falls farther away, where there are too many drops to follow each
// A drop belongs to a stream: drops of one size that fall one above the other through a box that repeats. Everything is
// a function of time, so nothing is stored, and the drops stay fixed in the world while the camera moves.
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
#include "vulkan-half.slang"
#endif
#include "rows.slang"
#include "weather-wind.slang"

#define DROP_LEVELS 2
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
    Rows<2*DROP_LEVELS> levels; // Metres of the box, drops in it, the first one, 0. Then the metres at which they come and go.
    float4 axis;            // Unit direction of the fall relative to the camera. w: rows of the shells that went by.
    float4 side;            // Unit axis across it. w: columns around.
    float4 shells;          // Metres of a row, half the way while the shutter is open, one over DropFrame::eye.w, 0.
    Rows<6> cells;          // For each shell: columns, the first one, their width in metres, radius in metres. Then extinction
                            // times its depth, share of cells with a drop, 1 for few large flakes, contrast.
    float4 around[4];       // Light from all around as a mean and one slope for each axis.
    float4 ambient;         // Uniform ambient light, exposed. w: scale that exposes `around`.
};
[[vk::binding(20,0)]] ConstantBuffer<DropFrame> drops : register(b2);

// Beyond the simulated drops lie shells around the direction of the fall. Each represents all drops between two
// distances: streaks in cells that slide along the shell and merge with the distance. The numbers of a shell come in
// pairs in DropFrame::cells. See detail::veilEdges.
static const uint VEIL_SHELLS=3u, VEIL_ACROSS=64u, VEIL_DOWN=36u;
static const float VEIL_EDGE[4]={4.4,9.5,21.,50.};
float veilRadius(uint i) { return drops.cells[2u*i].w; }
// The ray through a place in the picture. Its length for each metre along the view, then its unit direction.
float veilRay(float2 uv,out float3 ray) {
    float2 ndc=float2(2.*uv.x-1.,1.-2.*uv.y);
    ray=drops.forward.xyz+drops.right.xyz*(ndc.x*drops.right.w)+drops.up.xyz*(ndc.y*drops.up.w);
    float stretch=length(ray);
    ray/=stretch;
    return stretch;
}

// One streak as it is drawn, in the space of the camera.
struct Drop {
    float3 middle; // z is the distance along the view.
    uint size;     // Half its width in metres and the age of a splash in seconds, as two halves.
    float3 along;  // Half of its way while the shutter is open.
    float hides;   // Opacity at its middle. 0 draws nothing.
    float3 light;  // Exposed radiance.
    uint kind;     // Seed in 16 bits, then whether it is a splash.
};

#if defined(DROPS_COMPUTE)
#ifndef VEIL_LIGHT
[[vk::binding(21,0)]] RWStructuredBuffer<Drop> dropsOut : register(u0);
#endif
[[vk::binding(22,0)]] StructuredBuffer<float4> behind : register(t9);

float3 dropRandom(uint a,uint b) {
    uint x=windMix(a*0x9e3779b9u+b*0x85ebca6bu+0x2545f491u), y=windMix(x+0x3c6ef372u);
    return float3(x&0xffffu,x>>16u,y&0xffffu)*(1./65536.);
}
float dropWrap(float v,float size) { return v-size*floor(v/size+.5); } // Into [-size/2, size/2).

float3 dropSeen(float3 p,float3 eye,float3 x,float3 y,float3 z) { p-=eye; return float3(dot(p,x),dot(p,y),dot(p,z)); }

// Light from behind a drop at a place in the picture that is refracted to the eye. `way`: from the eye to it.
float3 dropBehind(float2 uv,float3 way) {
    float2 q=clamp(uv*float2(DROP_ACROSS,DROP_DOWN)-.5,0.,float2(DROP_ACROSS,DROP_DOWN)-1.);
    uint2 a=uint2(q), b=min(a+1u,uint2(DROP_ACROSS,DROP_DOWN)-1u);
    float2 f=q-float2(a);
    float4 seen=lerp(lerp(behind[a.x+DROP_ACROSS*a.y],behind[b.x+DROP_ACROSS*a.y],f.x),
                     lerp(behind[a.x+DROP_ACROSS*b.y],behind[b.x+DROP_ACROSS*b.y],f.x),f.y);
    return seen.rgb+seen.w*dropAround(way);
}

// The light of a drop or a flake, exposed. `seen` is its place in the space of the camera.
float3 dropLight(float3 p,float3 seen,bool flake) {
    float2 uv=float2(.5+.5*seen.x/(seen.z*drops.right.w),.5-.5*seen.y/(seen.z*drops.up.w));
    float3 way=normalize(p-drops.eye.xyz), around=dropBehind(uv,way), light;
    // A drop is a lens, see csBehind, and loses six per cent. A flake scatters the light from all directions.
    if(flake) light=.225*(around+dropAround(-way))+.45*dropAround(float3(0,1,0));
    else light=.94*around;
    light+=dropLights(p,way,uv*drops.screen.xy,seen.z,flake?.5:.75);
    return min(light*drops.clock.z,60000.);
}
#ifdef VEIL_LIGHT
[[vk::binding(24,0)]] [format("rgba16f")] WTexture2DArray<float4> veilOut : register(u0);
[numthreads(8,8,1)]
void csVeil(uint3 id:SV_DispatchThreadID) {
    if(id.x>=VEIL_ACROSS || id.y>=VEIL_DOWN || id.z>=VEIL_SHELLS) return;
    float2 uv=(float2(id.xy)+.5)/float2(VEIL_ACROSS,VEIL_DOWN);
    float3 ray;
    float stretch=veilRay(uv,ray), up=dot(ray,drops.axis.xyz);
    float away=veilRadius(id.z)/sqrt(max(.04,1.-up*up)), half=.5*(VEIL_EDGE[id.z+1u]-VEIL_EDGE[id.z]);
    bool flake=drops.snow.y>.5;
    float3 around=dropBehind(uv,ray), light;
    if(flake) light=.225*(around+dropAround(-ray))+.45*dropAround(float3(0,1,0));
    else light=.94*around;
    float open=0.;
    [unroll] for(uint k=0u;k<2u;++k) {
        float3 p=drops.eye.xyz+ray*(away+(k==0u?-.45:.45)*half);
        light+=.5*dropLights(p,ray,uv*drops.screen.xy,dot(p-drops.eye.xyz,drops.forward.xyz),flake?.5:.75);
        open+=.5*dropOpen(p);
    }
    // Gusts vary the density.
    float2 gust=windGust((drops.eye.xyz+ray*away).xz,drops.air.xy);
    open*=clamp(1.+1.6*drops.clock.y*gust.x,.3,1.9);
    veilOut.Store(id,float4(min(light*drops.clock.z,60000.),open));
}
#else

static const float SPLASH_LIFE=.2; // Seconds. A site then pauses for .6 to 1.4 times as long, out of phase with others.

// Spray at the impact of a drop on a surface that is open to the sky, for SPLASH_LIFE.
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

    // Constant for the whole stream: its index in the shuffle, its size and its speed.
    uint stream=index+level*0x10000u;
    float3 own=dropRandom(stream,0xffffu), sizes=dropRandom(stream,0xfffeu);
    bool flake=own.x<drops.snow.y;
    float width, fall;
    if(flake) {
        width=drops.snow.z*(.45+1.1*sizes.x*sizes.y+.5*sizes.z);
        fall=drops.snow.w*(.75+.5*sizes.y);
    } else {
        // The opacity of a drop grows with its area, so sizes are drawn from the area-weighted distribution.
        width=clamp(-log(max(1e-7,(1.-sizes.x)*(1.-sizes.y)*(1.-sizes.z)))*drops.rain.z,.0007,.006);
        fall=max(1.,9.65-10.3*exp(-600.*width));
    }
    // A whole number of boxes in a period, so that the time can wrap.
    float turns=max(1.,round(fall*DROP_PERIOD/box.x));
    fall=turns*box.x/DROP_PERIOD;

    // The box lies ahead of the camera. A drop that leaves it at the bottom enters at the top as another one.
    float3 centre=drops.eye.xyz+drops.forward.xyz*(.35*box.x);
    float y=own.y*box.x-fall*drops.clock.x;
    float below=floor((y-centre.y)/box.x+.5);
    y-=below*box.x;
    uint turn=uint(below-turns*floor(below/turns));
    float3 place=dropRandom(stream,turn);
    float2 xz=centre.xz+float2(dropWrap(place.x*box.x+drops.air.x-centre.x,box.x),dropWrap(place.y*box.x+drops.air.y-centre.z,box.x));
    // A drop moves with its gust, and the gusts move with the air. So its speed is constant and its path a straight
    // line.
    float2 wind=windAt(xz,drops.air.xy,drops.air.zw,drops.clock.y);
    float3 speed=float3(wind.x,-fall,wind.y);
    xz+=(wind-drops.air.zw)*((drops.eye.y-y)/fall);
    float3 now=float3(xz.x,y,xz.y), then=now-speed*drops.forward.w;
    if(flake) {
        // Turbulence: slow loops and a swing while it falls. A whole number of turns in a period.
        float2 t=(6.2831853/DROP_PERIOD)*(drops.clock.x-float2(0.,drops.forward.w));
        float3 slow=floor(6.+16.*sizes), quick=floor(60.+110.*sizes.zxy), phase=6.2831853*place.zxy;
        float swing=1.5*width;
        float3 loop=(.12+.25*own.z+.02*length(drops.air.zw))*float3(1.,.45,1.);
        now+=loop*sin(slow*t.x+phase)+swing*sin(quick*t.x+phase.yzx);
        then+=loop*sin(slow*t.y+phase)+swing*sin(quick*t.y+phase.yzx);
    }

    // Includes the motion of the camera while the shutter is open.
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

    // Its opacity: its share of the extinction in the box, spread over the streak.
    float3 ray=middle/far;
    float run=length(along-ray*dot(along,ray));
    float hides=(flake?drops.snow.x/max(1e-4,drops.snow.y):drops.rain.x/max(1e-4,1.-drops.snow.y))*box.x*box.x*box.x/box.y;
    // Most are faint and a few are bright.
    hides*=share*(flake?.6+.8*own.z:.25+3.*own.z*own.z*own.z);
    float wide=max(.5*width,(flake?.8:.9)*drops.eye.w*middle.z);
    // Defocus close to the camera: a near drop is widened by the aperture and its opacity reduced.
    float blur=.006*saturate(1.-.16*far);
    wide=sqrt(wide*wide+blur*blur);
    // A streak that stands for many is widened, which keeps it from being fully opaque.
    float full=(sqrt(2.0227*run*run+3.664*hides/(flake?.85:.7))-1.4222*run)/1.832;
    wide=max(wide,flake?min(full,1.7*wide):full); // The limit avoids very large flakes and gives up some extinction.
    drop.middle=middle;
    drop.along=along;
    drop.hides=hides/(wide*(1.4222*run+.916*wide)); // Over the area of dropShape.
    drop.size=f32tof16(wide);
    drop.light=dropLight(mean,middle,flake);
    drop.kind=(windMix(stream*31u+turn)>>16u)|(flake?1u<<17u:0u);
    dropsOut[id.x]=drop;
}

#endif
#elif defined(DROPS_BEHIND)
[[vk::binding(23,0)]] Texture2D<float4> scenePicture : register(t10);
[[vk::binding(21,0)]] RWStructuredBuffer<float4> behindOut : register(u0);

// A drop deflects light toward the eye by twice the refraction at its surface: little through its middle and 80 degrees
// at its rim. Half of its area looks more than 25 degrees away from the direct background. So a drop in front of a dark
// house is as bright as the surroundings. 64 samples, evenly over the whole area. Those outside the picture count in w,
// for dropAround. Lamps in the picture light the drops separately, so here their brightness is limited to a few times
// that of their surroundings.
[numthreads(1,1,1)]
void csBehind(uint3 id:SV_DispatchThreadID) {
    float2 ndc=float2(2.,-2.)*(float2(id.xy)+.5)/float2(DROP_ACROSS,DROP_DOWN)+float2(-1.,1.);
    float3 ray=normalize(float3(ndc*float2(drops.right.w,drops.up.w),1.)), u=normalize(cross(ray,float3(0,1,0))), v=cross(u,ray);
    float4 sum=0;
    float missed=0.;
    [loop] for(uint i=0u;i<64u;++i) {
        float face=(float(i)+.5)/64., turn=2.*(asin(sqrt(face))-asin(sqrt(face)/1.33)), at=2.3999632*float(i);
        float3 d=ray*cos(turn)+(u*cos(at)+v*sin(at))*sin(turn);
        float2 to=d.xy/(max(.01,d.z)*float2(drops.right.w,drops.up.w));
        if(d.z<=.01 || any(abs(to)>=1.)) { missed+=1./64.; continue; }
        float3 c=scenePicture.Load(int3(int2((.5+float2(.5,-.5)*to)*drops.screen.xy),0)).rgb;
        sum+=float4(c,1.)/(1.+.5*max(c.r,max(c.g,c.b)));
    }
    behindOut[id.x+DROP_ACROSS*id.y]=float4(sum.rgb*((1.-missed)/max(1e-6,sum.w)),missed);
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
    if((d.kind&0x10000u)!=0u) { p+=v*run; o.place.y+=run; } // The lower edge of a splash stays at its place.
    o.position=float4(p.x/drops.right.w,p.y/drops.up.w,.5*p.z,p.z);
    o.light=float4(d.light,d.hides);
    o.shape=float4(wide,run,f16tof32(d.size>>16u),d.middle.z);
    o.kind=d.kind;
    return o;
}
// Coverage of a place by a streak, 1 in its middle: soft across, and thin toward both ends. `wide` and `run` are half
// its width and half its length. Its sum over the plane is wide*(1.4222*run+.916*wide).
float dropShape(float2 place,float wide,float run) {
    float2 q=float2(place.x,max(0.,abs(place.y)-run))/wide;
    float r=saturate(1.-dot(q,q)), along=place.y/(run+wide);
    return r*r*saturate(1.-along*along);
}
float4 psDrop(DropVertex i):SV_Target0 {
    float behind=scenePicture.Load(int3(int2(i.position.xy),0)).w;
    float clear=behind>0.?saturate(8.*(behind-i.shape.w)):1.;
    if(clear<=0.) discard;
    float hides=0.;
    [branch] if((i.kind&0x10000u)!=0u) {
        // Several droplets on ballistic paths, over a fine spray.
        float t=i.shape.z, wide=max(.0016,.8*drops.eye.w*i.shape.w), part=saturate(.0016/wide);
        // A thin crown opens first.
        float2 crown=float2(.007+.25*t,.004+.35*t*saturate(1.-t*12.)), at=float2(abs(i.place.x),i.place.y);
        float2 rim=saturate((crown+wide-at)/(2.*wide));
        hides+=.35*saturate(1.-t*13.)*rim.x*rim.y*saturate(at.y/wide+1.)*(.4+.6*saturate(at.x/crown.x));
        float2 spray=float2(i.place.x,i.place.y-.012)/(.012+.35*t);
        hides+=.1*saturate(1.-dot(spray,spray))*saturate(1.-t*9.);
        [loop] for(uint k=0u;k<7u;++k) {
            uint h=windMix((i.kind&0xffffu)*16u+k);
            float2 v=float2((float(h&255u)*(1./255.)-.5)*.7,.3+float((h>>8u)&255u)*(.75/255.));
            float2 p=float2(v.x*t,v.y*t-4.9*t*t), step0=float2(v.x,v.y-9.8*t)*(.2*drops.forward.w), d=i.place-p;
            if(p.y<0.) continue;
            d-=step0*clamp(dot(d,step0)/max(1e-9,dot(step0,step0)),-1.,1.);
            float r=saturate(1.-dot(d,d)/(wide*wide));
            hides+=r*r*(.5+float(h>>24u)*(.5/255.));
        }
        hides=saturate(3.*hides*part*i.light.w*clear);
        return float4(i.light.rgb*hides,hides);
    }
    float2 place=i.place;
    [branch] if((i.kind&0x20000u)!=0u) {
        // A flake has an irregular outline and rotates.
        float turn=float(i.kind&0xffu)*(6.2831853/256.)+drops.clock.x*(float((i.kind>>8u)&0xffu)*(1./32.)-4.), around=atan2(place.y,place.x)+turn;
        place*=1.+.17*sin(2.*around)+.11*sin(3.*around+float(i.kind&15u))+.05*sin(7.*around);
    }
    hides=min(1.,dropShape(place,i.shape.x,i.shape.y)*i.light.w*clear);
    return float4(i.light.rgb*hides,hides);
}

[[vk::binding(24,0)]] Texture2DArray<float4> veilLight : register(t11);
[[vk::binding(25,0)]] SamplerState linearClamp : register(s0);
float4 vsVeil(uint id:SV_VertexID):SV_Position {
    float2 uv=float2((id<<1)&2,id&2);
    return float4(uv*float2(2,-2)+float2(-1,1),0,1);
}
float4 psVeil(float4 position:SV_Position):SV_Target0 {
    float behind=scenePicture.Load(int3(int2(position.xy),0)).w;
    float2 uv=position.xy*drops.screen.zw;
    float3 ray;
    float stretch=veilRay(uv,ray), reach=behind>0.?behind*stretch:1e9;
    float up=dot(ray,drops.axis.xyz), out1=sqrt(max(1e-4,1.-up*up));
    float around=atan2(dot(ray,cross(drops.axis.xyz,drops.side.xyz)),dot(ray,drops.side.xyz))*(.5/3.14159265)+.5;
    bool flake=drops.snow.y>.5;
    float size=flake?.5*drops.snow.z:.0008, row=drops.shells.x, run=drops.shells.y, far=1./out1;
    float sees=drops.shells.z*out1*stretch, slope=up*far/row; // Pixels in a metre on a shell of one metre.
    float3 light=0;
    float left=1.;
    // Unrolled, because browsers add a counter to every loop on Metal.
    [unroll] for(uint i=0u;i<VEIL_SHELLS;++i) {
        if(VEIL_EDGE[i]*far>reach+1.) break;
        float4 c=drops.cells[2u*i], e=drops.cells[2u*i+1u];
        float columns=c.x, column=c.z, a=around*columns+c.y, first=floor(a);
        uint own=(uint(int(first>=columns?first-columns:first))+i*0x3c6ef372u)*0x9e3779b9u;
        own=(own^(own>>15u))*0x2c1b3c6du;
        // Each column falls at its own speed, in steps that repeat when the row counter wraps.
        float speed=float(52u+(own>>27u))*(1./64.), v=c.w*slope-drops.axis.w*speed+float((own>>16u)&255u)*(1./256.), cell=floor(v);
        uint h=(own^(uint(int(cell))&63u))*0x7feb352du;
        h=(h^(h>>15u))*0x846ca68bu;
        uint more=h*0x9e3779b9u;
        float3 r=float3(h>>22u,(h>>12u)&1023u,more>>22u)*(1./1023.);
        float there=lerp(VEIL_EDGE[i],VEIL_EDGE[i+1u],float((more>>14u)&255u)*(1./255.))*far, clear=saturate(2.*(reach-there)+.5);
        // Without contrast where the columns merge.
        float sharp=e.w*saturate(.5*(6.2831853*sees/columns-1.5)), thick=e.x*far;
        float wide=min(max(size*(flake?.5+1.3*r.y*r.y:.6+.8*r.y),.7*c.w/sees),.22*column);
        float half=min(run*(flake?1.:.6+.4*(r.x+r.y)),.5*row-wide), strength=flake?.6+.8*r.z:.25+3.*r.z*r.z*r.z;
        if(e.z>0.) wide=clamp((.35+1.1*r.y*r.y)*sqrt(1.36*thick*column*row),wide,.35*column); // Flakes nearby are few and large.
        float2 place=float2((a-first-.5)*column-(r.x-.5)*(column-2.*wide),(v-cell-.5)*row-(float((h>>2u)&1023u)*(1./1023.)-.5)*(row-2.*(half+wide)));
        float shown=strength*column*row/(e.y*wide*(1.4222*half+.916*wide)); // Relative to the mean of the shell, in the middle of a streak.
        if(flake) sharp*=min(1.,.8/(thick*shown)); // Opacity is limited to one. The rest is spread evenly.
        float shape=float((more>>4u)&1023u)*(1./1023.)<e.y?dropShape(place,wide,half)*shown:0.;
        float4 lit=veilLight.SampleLevel(linearClamp,float3(uv,float(i)),0.);
        float hides=min(.8,thick*(1.-sharp+sharp*shape)*lit.a)*clear;
        light+=left*hides*lit.rgb;
        left*=1.-hides;
    }
    return float4(light,1.-left);
}
#endif
