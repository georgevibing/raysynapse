#ifndef WEATHER_GROUND
#define WEATHER_GROUND
// Effect of rain, snow and dust on a surface. Stock materials call groundCover, and a host shader can. It reads part
// AIR_GROUND of the fog volume. Matches raysynapse/device/weather.hpp:
//   0 wetness, puddles   1 metres of snow, dust   2 rain in millimetres an hour, seconds wrapped at 60
//   3 wind over the ground in metres a second, toward x and z   4 metres toward x and z for each metre of fall
//   5 colour of dust, 8 bits each, and how far the snow is melting, 0 to 1
//   8 on: a tile of 128 x 128 random heights, two texels to an element. See groundGrain.
#include "weather-wind.slang"
#include "weather-shelter.slang"

struct GroundState { float wetness, puddles, snow, dust, rain, seconds; float2 wind, lean; float3 dustColor; float melting; uint tile; };
GroundState groundRead(uint at) {
    GroundState g;
    float4 a=float4(asfloat(SHELTER_MAP[at]),asfloat(SHELTER_MAP[at+1u]));
    g.wetness=a.x; g.puddles=a.y; g.snow=a.z; g.dust=a.w;
    float2 b=asfloat(SHELTER_MAP[at+2u]);
    g.rain=b.x; g.seconds=b.y;
    g.wind=asfloat(SHELTER_MAP[at+3u]);
    g.lean=asfloat(SHELTER_MAP[at+4u]);
    uint2 c=SHELTER_MAP[at+5u];
    g.dustColor=float3(c.x&255u,(c.x>>8u)&255u,(c.x>>16u)&255u)/255.;
    g.melting=asfloat(c.y);
    g.tile=at+8u;
    return g;
}

float groundNoise(float2 p) { // Smooth, in [0, 1].
    float2 cell=floor(p), f=p-cell, s=f*f*(3.-2.*f);
    uint2 q=uint2(int2(cell));
    uint x0=q.x*0x9e3779b9u, x1=x0+0x9e3779b9u, y0=q.y*0x85ebca6bu, y1=y0+0x85ebca6bu;
    uint4 h=uint4(x0^y0,x1^y0,x0^y1,x1^y1);
    float4 v=float4(((h^(h>>15u))*0x2c1b3c6du)>>16u)*(1./65535.);
    return lerp(lerp(v.x,v.y,s.x),lerp(v.z,v.w,s.x),s.y);
}
// The same with its slope toward x and y, and the height in z.
float3 groundHills(float2 p) {
    float2 cell=floor(p), f=p-cell, s=f*f*(3.-2.*f), d=6.*f*(1.-f);
    uint2 q=uint2(int2(cell));
    uint x0=q.x*0x9e3779b9u, x1=x0+0x9e3779b9u, y0=q.y*0x85ebca6bu, y1=y0+0x85ebca6bu;
    uint4 h=uint4(x0^y0,x1^y0,x0^y1,x1^y1);
    float4 v=float4(((h^(h>>15u))*0x2c1b3c6du)>>16u)*(1./65535.);
    return float3(d*float2(lerp(v.y-v.x,v.w-v.z,s.y),lerp(v.z-v.x,v.w-v.y,s.x)),lerp(lerp(v.x,v.y,s.x),lerp(v.z,v.w,s.x),s.y));
}
// Random heights in [0, 1] on grids of .2, .8, 1.6 and .4 metres. They repeat after 25.6 metres. `slope` is the
// gradient of the first per metre.
float4 groundTexel(uint tile,uint2 at) {
    uint i=at.x+128u*at.y;
    uint2 pair=SHELTER_MAP[tile+(i>>1u)];
    // Unpacked manually, because the HLSL intrinsic needs shader model 6.6.
    return float4((uint4((i&1u)!=0u?pair.y:pair.x)>>uint4(0u,8u,16u,24u))&255u)/255.;
}
float4 groundGrain(uint tile,float2 p,out float2 slope) {
    p*=5.;
    float2 cell=floor(p), f=p-cell, s=f*f*(3.-2.*f), d=30.*f*(1.-f);
    uint2 a=uint2(int2(cell))&127u, b=(a+1u)&127u;
    float4 m=groundTexel(tile,a), n=groundTexel(tile,uint2(b.x,a.y)), o=groundTexel(tile,uint2(a.x,b.y)), q=groundTexel(tile,b);
    slope=d*float2(lerp(n.x-m.x,q.x-o.x,s.y),lerp(o.x-m.x,q.x-n.x,s.x));
    return lerp(lerp(m,n,s.x),lerp(o,q,s.x),s.y);
}

// The slope of the water around recent impacts of drops. `rate` is the rain in mm/h.
float2 groundRings(float2 p,float seconds,float rate) {
    float2 slope=0;
    [unroll] for(uint k=0u;k<3u;++k) {
        float size=k==0u?.21:k==1u?.29:.17;
        float2 q=mul(k==0u?float2x2(1,0,0,1):k==1u?float2x2(.8,.6,-.6,.8):float2x2(.28,-.96,.96,.28),p)/size+17.3*float(k);
        float2 cell=floor(q);
        uint h=windMix(uint(int(cell.x))*0x9e3779b9u+uint(int(cell.y))*0x85ebca6bu+k);
        // 60 to 91 drops a minute can hit a cell. The share that does follows the rain.
        float beat=seconds*(1.+float(h&31u)/60.)+float(h>>16u)*(1./65536.);
        float turn=floor(beat), age=beat-turn;
        uint own=windMix(h+uint(turn-60.*floor(turn/60.)));
        if(float(own&255u)>255.*saturate(.1+.3*sqrt(rate))) continue;
        float2 d=q-cell-.5-.16*(float2((own>>8u)&255u,(own>>16u)&255u)*(2./255.)-1.);
        float r=length(d), front=.36*age;
        float x=(r-front)*(28./(1.+age));
        float wave=sin(x)*exp(-.12*x*x)*(1.-age)*(1.-age)*smoothstep(0.,.06,age);
        slope+=d/max(.02,r)*wave;
    }
    return slope;
}

// The roughness of a surface whose slopes a pixel averages. `spread` is twice the variance of a slope.
float groundRougher(float rough,float spread) { return sqrt(sqrt(rough*rough*rough*rough+spread)); }

// Surface properties after the weather is applied.
struct GroundCover {
    float3 base; float rough, metal; float3 normal;
    float water; // 1 under standing water.
    float snow;  // Share of snow.
};
// `face` is the normal without the bumps, `height` the height within the material in [0, 1] or .5 if it is not known,
// `pixel` the metres that a pixel covers there, `open` the share that rain and snow reach. `halfway` is the unit half
// vector between the directions to the eye and to the sun, for glints in the snow, or 0. `wetting` holds the shares of
// Material::wetting, see wettingShares. In dry weather the surface is unchanged.
GroundCover groundCover(GroundState g,float3 base,float rough,float metal,float3 normal,float3 face,float3 p,float height,float pixel,float open,float3 halfway=0.,float4 wetting=float4(1,0,0,0)) {
    GroundCover c;
    c.base=base; c.rough=rough; c.metal=metal; c.normal=normal; c.water=c.snow=0.;
    [branch] if(g.dust>0.) {
        float lies=saturate(1.5*g.dust-.5+.7*height)*smoothstep(.35,.85,face.y)*g.dust;
        c.base=lerp(c.base,.55*g.dustColor,lies);
        c.rough=lerp(c.rough,.92,lies);
        c.metal*=1.-lies;
    }
    if(open<=0. || g.wetness+g.puddles+g.snow<=0.) return c;
    bool floors=face.y>.6;
    float along=0.;
    if(!floors) along=dot(p.xz,normalize(float2(-face.z,face.x)+1e-4));
    float2 bend;
    float4 grain=groundGrain(g.tile,floors?p.xz:float2(along,p.y),bend);
    float fine=grain.x, middle=grain.y;
    [branch] if(g.wetness+g.puddles>0.) {
        // Walls receive rain driven by the wind and water that runs down from above, in streaks.
        float takes=1.;
        [branch] if(face.y<.7) {
            float runs=groundNoise(float2(along*2.3,p.y*.21))*groundNoise(float2(along*11.,p.y*.5+(g.rain>0.?g.seconds*.5:0.)));
            float faces=saturate(dot(face,normalize(float3(-g.lean.x,1.,-g.lean.y)))*1.25+.06);
            takes=lerp(saturate(faces+.9*runs*step(1e-4,g.rain+g.wetness)),1.,smoothstep(.3,.7,face.y));
        }
        float wet=saturate(g.wetness*1.35-.35*(.5*fine+.5*middle)*(1.-g.wetness))*open*takes;
        float foliage=saturate(wetting.w);
        // Water fills the pores of a surface, which darkens it. Metal and a sealed surface have none. Without a
        // statement a surface has the more of them the rougher it is (Lagarde 2013).
        float porous=saturate(wetting.z+(wetting.x+foliage)*saturate((c.rough-.5)*2.5))*(1.-c.metal);
        c.base*=lerp(1.,lerp(.42+.2*(1.-porous),.88,foliage),wet*porous);
        // Then a glossy film forms over them, first in the pits. It dries before the darkening ends. It is deep and
        // smooth where the ground is low, and stones that stand out of it break the reflection. Foliage sheds it.
        float film=(1.-foliage)*saturate(4.*(1.6*wet-.45-.5*middle-.25*fine-.45*height));
        float stands=smoothstep(.32,.68,.4*grain.z+.3*middle+.18*grain.w+.12*fine+.15*(height-.5));
        // At a distance one pixel covers many slopes, which together reflect like a rougher surface.
        float slopes=.0128*smoothstep(.05,1.5,pixel);
        c.rough=lerp(c.rough,min(c.rough,groundRougher(.1+.26*stands,slopes)),film);
        c.rough=lerp(c.rough,min(c.rough,.75),wet*foliage);
        c.normal=normalize(lerp(c.normal,face,(.8-.55*stands)*film));
        float level=(1.-foliage)*smoothstep(.9975,.9997,face.y); // Water runs off a slope of 2 to 7 in 100.
        [branch] if(g.puddles>0. && level>0.) {
            // Hollows of a few metres with ragged edges, and the pits of the material itself.
            float hollow=.52*groundNoise(p.xz*.37+float2(3.1,7.7))+.3*middle+.1*fine+.08*height;
            float deep=(.62*g.puddles-hollow+.05)*8.;
            float water=saturate(deep)*level*open*saturate(4.*g.puddles);
            float2 slope=0;
            [branch] if(water>0. && g.rain>0. && pixel<.05) slope=groundRings(p.xz,g.seconds,g.rain)*.16*(1.-smoothstep(.012,.05,pixel));
            float speed=length(g.wind);
            [branch] if(speed>1. && pixel<.06) {
                float2 q=p.xz*13.-g.wind*(g.seconds*1.7);
                slope+=(float2(groundNoise(q),groundNoise(q.yx+9.2))-.5)*.012*min(speed,12.)*(1.-smoothstep(.015,.06,pixel));
            }
            float ruffled=g.rain>0.?.05+.12*smoothstep(.008,.05,pixel)*saturate(.3*sqrt(g.rain)):.02;
            // Waves below the size of a pixel, by the variance of their slopes.
            ruffled=groundRougher(ruffled,1.2e-5*min(speed*speed,144.)*smoothstep(.015,.06,pixel));
            c.base*=lerp(1.,.8,water);
            c.rough=lerp(c.rough,ruffled,water);
            c.normal=normalize(lerp(c.normal,float3(-slope.x,1.,-slope.y),water));
            c.water=water;
        }
    }
    [branch] if(g.snow>0.) {
        float patch=.5*middle+.3*fine+.2*height;
        // Thin snow collects in the pits first. From about two centimetres it covers level ground completely. Below
        // a cover less has fallen, but deep snow still reaches a sill.
        float fallen=g.snow*open*open;
        float thick=saturate(fallen*(60.-20.*g.melting)-patch*(1.-saturate(fallen*25.))*1.1);
        float lies=smoothstep(.0,.35,thick)*smoothstep(.5,.78,face.y+.25*(patch-.5)*(1.-face.y)*4.+.04*(normal.y-face.y))*saturate(open*12.-.4);
        float3 white=lerp(float3(.89,.9,.91),float3(.62,.64,.66),.7*g.melting);
        // Wind forms drifts of some centimetres over a few metres. Less light reaches the hollows.
        float3 wide=groundHills(p.xz*float2(.38,.52)+float2(5.3,1.9)), fresh=groundHills(p.xz*1.3+3.7);
        float deep=saturate(fallen*12.)*(1.-smoothstep(.3,1.5,pixel));
        white*=lerp(1.,.86+.1*wide.z+.04*fresh.z,deep);
        float2 soft=-bend*(.02*(1.-smoothstep(.02,.12,pixel)))-(wide.xy*float2(.046,.062)+fresh.xy*.026)*deep;
        float3 bed=normalize(lerp(face,float3(0,1,0),.35)+float3(soft.x,0.,soft.y));
        c.base=lerp(c.base,white,lies);
        c.metal*=1.-lies;
        c.rough=lerp(c.rough,lerp(.85,.45,g.melting),lies);
        c.normal=normalize(lerp(c.normal,bed,lies));
        c.water*=1.-lies;
        c.snow=lies;
        // Glints: crystals are oriented randomly, and the few that reflect the sun to the eye change with each step. A
        // cell is .35 to .7 of a pixel wide at any distance, and at least half a millimetre.
        [branch] if(lies>.5 && pixel<.02 && g.melting<.8 && halfway.y>.3) {
            float size=exp2(floor(log2(max(.0006,.7*pixel))));
            float2 cell=floor(p.xz/size);
            uint h=windMix(uint(int(cell.x))*0x9e3779b9u+uint(int(cell.y))*0x85ebca6bu+uint(int(log2(size)+40.)));
            float a=float(h&0xffffu)*(6.2831853/65535.), y=float(h>>16u)*(1./65535.), r=sqrt(1.-y*y);
            if(dot(float3(r*cos(a),y,r*sin(a)),halfway)>.998) { c.normal=halfway; c.rough=.3; }
        }
    }
    return c;
}
#endif
