#ifndef WEATHER_GROUND
#define WEATHER_GROUND
// What rain, snow and dust do to a surface. Stock materials call groundCover, and an own shader can. It reads part
// AIR_GROUND of the fog volume, 8 elements. Matches engine/device/weather.hpp:
//   0 wetness, puddles   1 metres of snow, dust   2 rain in millimetres an hour, seconds wrapped at 60
//   3 wind over the ground in metres a second, toward x and z   4 metres toward x and z for each metre of fall
//   5 colour of dust, 8 bits each, and how far the snow is melting, 0 to 1
#include "weather-wind.slang"
#include "weather-shelter.slang"

struct GroundState { float wetness, puddles, snow, dust, rain, seconds; float2 wind, lean; float3 dustColor; float melting; };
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
    return g;
}

float groundNoise(float2 p) { // Smooth, in [0, 1].
    float2 cell=floor(p), f=p-cell, s=f*f*(3.-2.*f);
    uint2 q=uint2(int2(cell));
    uint x0=q.x*0x9e3779b9u, x1=x0+0x9e3779b9u, y0=q.y*0x85ebca6bu, y1=y0+0x85ebca6bu;
    float4 h=float4(uint4(windMix(x0+y0),windMix(x1+y0),windMix(x0+y1),windMix(x1+y1))&0xffffu)*(1./65535.);
    return lerp(lerp(h.x,h.y,s.x),lerp(h.z,h.w,s.x),s.y);
}

// The slope of the water where drops have just hit it. `rate` is the rain in mm/h.
float2 groundRings(float2 p,float seconds,float rate) {
    float2 slope=0;
    [unroll] for(uint k=0u;k<3u;++k) {
        float size=k==0u?.21:k==1u?.29:.17;
        float2 q=mul(k==0u?float2x2(1,0,0,1):k==1u?float2x2(.8,.6,-.6,.8):float2x2(.28,-.96,.96,.28),p)/size+17.3*float(k);
        float2 cell=floor(q);
        uint h=windMix(uint(int(cell.x))*0x9e3779b9u+uint(int(cell.y))*0x85ebca6bu+k);
        // 60 to 91 drops a minute can hit a cell. How many of them do follows the rain.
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

// What the weather makes of a surface.
struct GroundCover {
    float3 base; float rough, metal; float3 normal;
    float water; // 1 under standing water.
    float snow;  // Share of snow.
};
// `face` is the normal without the bumps, `height` the height within the material in [0, 1] or .5, `pixel` the metres
// that a pixel covers there, `open` the share that rain and snow reach. `halfway` is the unit way between those to the eye
// and to the sun, for crystals in the snow that shine, or 0. All of it leaves the surface as it was in dry weather.
GroundCover groundCover(GroundState g,float3 base,float rough,float metal,float3 normal,float3 face,float3 p,float height,float pixel,float open,float3 halfway=0.) {
    GroundCover c;
    c.base=base; c.rough=rough; c.metal=metal; c.normal=normal; c.water=c.snow=0.;
    float3 up=normalize(float3(-g.lean.x,1.,-g.lean.y));
    float faces=saturate(dot(face,up)*1.25+.06), level=smoothstep(.985,.9985,face.y);
    [branch] if(g.dust>0.) {
        float lies=saturate(1.5*g.dust-.5+.7*height)*smoothstep(.35,.85,face.y)*g.dust;
        c.base=lerp(c.base,.55*g.dustColor,lies);
        c.rough=lerp(c.rough,.92,lies);
        c.metal*=1.-lies;
    }
    [branch] if(g.wetness+g.puddles>0.) {
        float broad=groundNoise(p.xz*.37+float2(3.1,7.7)), middle=groundNoise(p.xz*1.27), fine=groundNoise(p.xz*5.1+p.y*3.);
        // Walls take the rain that is blown against them and what runs down from above, in streaks.
        float runs=0.;
        if(face.y<.9) {
            float along=dot(p.xz,normalize(float2(-face.z,face.x)+1e-4));
            runs=groundNoise(float2(along*2.3,p.y*.21))*groundNoise(float2(along*11.,p.y*.5+(g.rain>0.?g.seconds*.5:0.)));
        }
        float wet=saturate(g.wetness*1.35-.35*(.5*fine+.5*middle)*(1.-g.wetness)-.0)*open;
        wet*=lerp(saturate(faces+.9*runs*step(1e-4,g.rain+g.wetness)),1.,smoothstep(.3,.7,face.y));
        // Pores fill with water, which swallows light. Metal and smooth paint have none.
        float porous=saturate((c.rough-.5)*2.5)*(1.-c.metal);
        c.base*=lerp(1.,.42+.2*(1.-porous),wet*porous);
        // Then a film closes over them and shines, first in the pits. It dries before the dark goes. Its roughness stays
        // below that from which reflections of the picture take four rays for each pixel.
        float film=saturate(4.*(1.6*wet-.45-.5*middle-.25*fine-.45*height));
        c.rough=lerp(c.rough,min(c.rough,.19),film);
        c.normal=normalize(lerp(c.normal,face,.55*film));
        [branch] if(g.puddles>0. && level>0.) {
            // Hollows of a few metres with ragged edges, and the pits of the material itself.
            float hollow=.52*broad+.3*middle+.1*fine+.08*height;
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
            c.base*=lerp(1.,.8,water);
            c.rough=lerp(c.rough,ruffled,water);
            c.normal=normalize(lerp(c.normal,float3(-slope.x,1.,-slope.y),water));
            c.water=water;
        }
    }
    [branch] if(g.snow>0.) {
        float patch=groundNoise(p.xz*1.1+31.)*.5+groundNoise(p.xz*6.3)*.3+.2*height;
        // A dusting gathers in the pits and on the lee, two centimetres close.
        float thick=saturate(g.snow*(60.-20.*g.melting)-patch*(1.-saturate(g.snow*25.))*1.1);
        float lies=smoothstep(.0,.35,thick)*smoothstep(.5,.78,face.y+.25*(patch-.5)*(1.-face.y)*4.+.04*(normal.y-face.y))*saturate(open*1.3-.3*patch);
        float3 white=lerp(float3(.86,.885,.92),float3(.62,.64,.68),.7*g.melting);
        float2 q=p.xz*9.;
        float2 soft=float2(groundNoise(q)-groundNoise(q+float2(.7,0.)),groundNoise(q)-groundNoise(q+float2(0.,.7)))*.16*(1.-smoothstep(.02,.12,pixel));
        float3 bed=normalize(lerp(face,float3(0,1,0),.35)+float3(soft.x,0.,soft.y));
        c.base=lerp(c.base,white,lies);
        c.metal*=1.-lies;
        c.rough=lerp(c.rough,lerp(.85,.45,g.melting),lies);
        c.normal=normalize(lerp(c.normal,bed,lies));
        c.water*=1.-lies;
        c.snow=lies;
        // Crystals lie every way. The few that mirror the sun into the eye sparkle, others with each step. A pixel
        // holds one to four cells at any distance.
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
