// The programs of Quality::weather. See engine/device/weather.hpp.
//   csShelter  packs the map of what keeps rain away, drawn as depth from above
//   csSquares  finds the highest and the lowest around each of its squares
//   csMask     works out how open the lowest ground of each square is
//   csBehind, csDrops, vsDrop, psDrop  are those of weather-drops.slang, lit like the fog of the view
#if defined(SHELTER_PACK)
[[vk::binding(3,0)]] Texture2D<float> above : register(t3); // 1 at the top of the map, 0 where nothing is.
[[vk::binding(21,0)]] RWStructuredBuffer<uint2> packed : register(u0);
static const uint SHELTER_ACROSS=768u, SHELTER_HEADER=8u, SHELTER_SQUARE=8u; // detail::shelterAcross, shelterSquare.
static const float SHELTER_LEVEL=.4; // As in weather-shelter.slang.
float above1(int2 at) { return above.Load(int3(clamp(at,0,int(SHELTER_ACROSS)-1),0)); }

uint height(uint2 at) {
    float z=above.Load(int3(at,0));
    return z>0.?1u+uint(saturate(z)*65534.+.5):0u;
}
[numthreads(8,8,1)]
void csShelter(uint3 id:SV_DispatchThreadID) {
    uint2 at=uint2(4u*id.x,id.y);
    if(any(at>=SHELTER_ACROSS)) return;
    packed[SHELTER_HEADER+id.x+(SHELTER_ACROSS/4u)*id.y]=uint2(height(at)|(height(at+uint2(1,0))<<16u),
                                                              height(at+uint2(2,0))|(height(at+uint2(3,0))<<16u));
}
uint around(int2 square) {
    float low=1., high=0.;
    [loop] for(int i=0;i<9*int(SHELTER_SQUARE*SHELTER_SQUARE);++i) {
        int2 at=(square-1)*int(SHELTER_SQUARE)+int2(i%int(3u*SHELTER_SQUARE),i/int(3u*SHELTER_SQUARE));
        float z=above.Load(int3(clamp(at,0,int(SHELTER_ACROSS)-1),0));
        low=min(low,z); high=max(high,z);
    }
    return (low>0.?1u+uint(saturate(low)*65534.):0u)|((high>0.?1u+uint(saturate(high)*65534.+.99):0u)<<16u);
}
[numthreads(8,8,1)]
void csSquares(uint3 id:SV_DispatchThreadID) {
    uint n=SHELTER_ACROSS/SHELTER_SQUARE;
    if(2u*id.x>=n || id.y>=n) return;
    packed[SHELTER_HEADER+SHELTER_ACROSS*SHELTER_ACROSS/4u+id.x+n/2u*id.y]=uint2(around(int2(2*id.x,id.y)),around(int2(2*id.x+1,id.y)));
}
// The search of shelterOpen once for each texel, for the ground that most of a picture shows. After csSquares.
[numthreads(8,8,1)]
void csMask(uint3 id:SV_DispatchThreadID) {
    uint2 at=uint2(8u*id.x,id.y);
    if(any(at>=SHELTER_ACROSS)) return;
    uint n=SHELTER_ACROSS/SHELTER_SQUARE, i=at.x/SHELTER_SQUARE+n*(at.y/SHELTER_SQUARE), squares=SHELTER_HEADER+SHELTER_ACROSS*SHELTER_ACROSS/4u;
    uint2 pair=packed[squares+(i>>1u)], mask=~0u;
    uint both=(i&1u)!=0u?pair.y:pair.x;
    float range=asfloat(packed[4].x), low=float(max(both&0xffffu,1u)-1u)/65534.+SHELTER_LEVEL/range;
    float above=(float(max(both>>16u,1u)-1u)/65534.-low)*range;
    if(above>0. && (both&0xffffu)!=0u) {
        float reach=clamp(asfloat(packed[1].y)*float(SHELTER_ACROSS)*(.2+.12*above)*(1.+2.*length(asfloat(packed[2]))),1.,7.); // As in shelterOpen.
        mask=0u;
        [loop] for(uint k=0u;k<8u;++k) {
            uint open=0u;
            [loop] for(uint t=0u;t<16u;++t) {
                float a=2.3999632*float(t)+.4;
                int2 q=int2(floor(float2(at.x+k,at.y)+.5+float2(cos(a),sin(a))*(reach*sqrt((float(t)+.5)*.0625))));
                if(above1(q)<=low) ++open;
            }
            mask[k>>2u]|=uint(smoothstep(0.,16.,float(open))*255.+.5)<<(8u*(k&3u));
        }
    }
    packed[squares+n*n/2u+id.x+SHELTER_ACROSS/8u*id.y]=mask;
}
#else
#ifdef DROPS_COMPUTE
#include "types.slang"
#include "constants.slang"
#include "medium.slang"
#include "air-light.slang"
#include "air-lamps.slang"
// The air of the view, for the map of shelter and what the clouds leave of the sun. See fog.slang.
[[vk::binding(12,0)]] StructuredBuffer<uint2> airOfView : register(t8);
#define FOG_PASS 1
#define AIR_DATA airOfView
#define SHELTER_MAP airOfView
#include "fog.slang"
#include "weather-wind.slang"
#include "weather-shelter.slang"
float dropOpen(float3 p);
float3 dropGround(float2 xz);
float3 dropAround(float3 n);
float3 dropLights(float3 p,float3 way,float2 pixel,float z,float g);
#endif
#include "weather-drops.slang"
#ifdef DROPS_COMPUTE
float dropOpen(float3 p) { return airHas(AIR_SHELTER)?shelterDrop(shelterRead(airPart(AIR_SHELTER)),p):1.; }
// Where what falls through a place on the level of the map ends.
float3 dropGround(float2 xz) {
    if(!airHas(AIR_SHELTER)) return float3(xz.x,-1e6,xz.y);
    Shelter s=shelterRead(airPart(AIR_SHELTER));
    float2 q=shelterPlace(s,float3(xz.x,s.level,xz.y));
    if(any(q<0.) || any(q>=float(s.across))) return float3(xz.x,-1e6,xz.y);
    float y=shelterHeight(s,int2(q));
    return float3(xz.x-s.lean.x*(y-s.level),y,xz.y-s.lean.y*(y-s.level));
}
// What comes from around a direction, over pi and exposed.
float3 dropAround(float3 n) {
    return max(0.,drops.around[0].rgb+drops.around[1].rgb*n.x+drops.around[2].rgb*n.y+drops.around[3].rgb*n.z)*drops.ambient.w+drops.ambient.rgb;
}
// Sun and lamps on their way through a drop toward the eye.
float3 dropLights(float3 p,float3 way,float2 pixel,float z,float g) {
    float3 sun=airSun(), sum=0.;
    [branch] if(any(sun>0.) && airHas(AIR_CLOUDS)) sun*=cloudSun(p,airPart(AIR_CLOUDS));
    [branch] if(any(sun>0.)) sum=singleScatter(sun*fogSun(p),0.,1.,1.,dot(way,frame.direction.xyz),g);
    float3 d=frame.pointPosition.xyz-p;
    [branch] if(any(frame.pointIntensity.rgb>0.) && dot(d,d)>0.) {
        float shadow=1.;
#ifdef SHADOW_PAGES
        shadow=pageVisibility(PAGE_POINT,p,normalize(d),normalize(d));
#endif
        sum+=singleScatter(frame.pointIntensity.rgb*shadow/max(.05,dot(d,d)),0.,1.,1.,dot(way,normalize(d)),g);
    }
    // The lists follow the picture of the scene, which can be smaller than what is shown.
    sum+=fogLights(p,way,1.,g,pixel*drops.screen.zw*frame.screen.xy,z);
    return sum*frame.reserved[1].x;
}
#endif
#endif
