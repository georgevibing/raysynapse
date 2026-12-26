// A stock or host material in the weather, for the camera programs. Included after readSurface.
#include "weather-ground.slang"

// How high a texel lies in its material, 0 to 1, as far as its colour tells: joints, cracks and pits are darker than
// what is around them. The small levels of the map hold what is around.
float surfaceRelief(float3 base,float3 tint,float2 uv) {
    float3 around=albedo.SampleLevel(wrap,uv,6.).rgb*tint;
    float3 grey=float3(.2126,.7152,.0722);
    float mean=dot(around,grey);
    return mean>1e-4 ? saturate(.5+.8*(dot(base,grey)/mean-1.)) : .5;
}
// `face` is the normal without bumps on the side that is seen. `pixel` is how many metres a pixel covers there.
void weatherSurface(inout Surface s,inout Instance a,float3 p,float3 face,float2 uv,float3 tint,float pixel) {
    float open=1., below=1e3;
    GroundState g=groundRead(airPart(AIR_GROUND));
    [branch] if(airHas(AIR_SHELTER)) {
        Shelter map=shelterRead(airPart(AIR_SHELTER));
        open=shelterOpen(map,p+face*.15,.1,face);
        if(g.snow>0. && abs(face.y)<.5 && pixel<.02) below=shelterEdge(map,p,face);
    }
    GroundCover c=groundCover(g,s.base.rgb,s.rough,s.metal,s.n,face,p,
                              surfaceRelief(s.base.rgb,tint,uv),pixel,open,
                              unit(unit(frame.eyeTime.xyz-p)+unit(frame.direction.xyz)),below);
    s.base.rgb=c.base;
    s.rough=c.rough;
    s.metal=c.metal;
    s.n=c.normal;
    float over=max(c.water,c.snow);
    s.ao=lerp(s.ao,1.,over);
    a.detail.xyz*=1.-over; // A coat, a brush: both end up below.
    a.emissive.rgb*=1.-c.snow;
    // Snow and water lie on a pane as on anything else.
    [flatten] if(a.surface.w<0.) s.base.a=max(s.base.a,c.snow);
}
