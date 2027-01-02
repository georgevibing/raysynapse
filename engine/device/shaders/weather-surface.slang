// A stock or host material in the weather, for the camera programs. Included after readSurface.
#include "weather-ground.slang"

// `face` is the normal without bumps on the side that is seen. `pixel` is how many metres a pixel covers there.
void weatherSurface(inout Surface s,inout Instance a,float3 p,float3 face,float pixel) {
    float open=1.;
    GroundState g=groundRead(airPart(AIR_GROUND));
    [branch] if(airHas(AIR_SHELTER)) {
        Shelter map=shelterRead(airPart(AIR_SHELTER));
        open=shelterOpen(map,p+face*.15,.1,face);
    }
#ifdef MATERIAL
    float4 wetting=s.wetting;
    float height=s.height;
#else
    float4 wetting=wettingShares(wettingOf(a));
    float height=.5; // No map of a stock material holds one.
#endif
    GroundCover c=groundCover(g,s.base.rgb,s.rough,s.metal,s.n,face,p,height,pixel,open,
                              unit(unit(frame.eyeTime.xyz-p)+unit(frame.direction.xyz)),wetting);
    s.base.rgb=c.base;
    s.rough=c.rough;
    s.metal=c.metal;
    s.n=c.normal;
    float over=max(c.water,c.snow);
    s.ao=lerp(s.ao,1.,over);
    a.detail.xyz*=1.-over; // A coat and a brushed finish are covered.
    a.emissive.rgb*=1.-c.snow;
    // Snow and water also cover a transparent pane.
    [flatten] if(a.surface.w<0.) s.base.a=max(s.base.a,c.snow);
}
