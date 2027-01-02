// Illumination by lightning. The light comes from straight stretches of its channel: three in the cloud and one from
// the cloud to the ground. `places`: their ends in kilometres, as gpu::detail::FlashPlaces in
// raysynapse/device/open-sky-bolt.hpp. All results are for a flash of one unit: multiply them by FlashPlaces::color, which
// changes over time.
#ifndef OPEN_SKY_FLASH
#define OPEN_SKY_FLASH
#include "rows.slang"
// Mean of 1/distance^2 along a stretch from a to b, seen from p. near: the place of it that lies closest.
// `wide`: squared kilometres within which the light no longer grows.
float flashStretch(float3 p,float3 a,float3 b,float wide,out float3 near) {
    float3 v=b-a, to=p-a; float size=max(1e-3,length(v)); v/=size;
    float along=dot(to,v), beside=sqrt(max(0.,dot(to,to)-along*along)+wide);
    near=a+v*clamp(along,0.,size);
    return (atan((size-along)/beside)+atan(along/beside))/(beside*size);
}
// The mean of that over the part from s0 to s1 of the ray p+s*d, for steps that are longer than the bright part around
// the channel. away: shortest distance of the ray to it there.
float flashAlong(float3 p,float3 d,float s0,float s1,float3 a,float3 b,float wide,out float away) {
    float3 v=b-a, to=a-p; float size=max(1e-3,length(v)); v/=size;
    // Stays accurate for a ray along the channel, where a coarse lower bound gives a dark disc.
    float c=dot(d,v), slant=1.-c*c+1e-6, y=dot(to,v), off=dot(to,d)-c*y, closest=off/slant;
    float beside=sqrt(max(0.,dot(to,to)-y*y-off*off/slant)+wide); slant=sqrt(slant);
    float s=clamp(closest,s0,s1), along=dot(p+d*s-a,v), l=slant*(s0-closest)/beside, r=slant*(s1-closest)/beside;
    away=beside*sqrt(1.+slant*slant*(s-closest)*(s-closest)/(beside*beside));
    float sum=sign(r)*log(abs(r)+sqrt(r*r+1.))-sign(l)*log(abs(l)+sqrt(l*l+1.));
    return (atan((size-along)/away)+atan(along/away))/size*sum/(slant*max(1e-4,s1-s0));
}
// Light of the four stretches at p, and its mean direction and distance.
struct FlashFall { float light; float3 to; float away; };
FlashFall flashFall(float3 p,Rows<6> places,float wide) {
    FlashFall o; o.light=0.; o.to=0; o.away=1e3; float3 near; float most=0.;
    [unroll] for(int k=0;k<4;++k) {
        int i=k<3 ? k : 4; float share=k<3 ? places[0].w : places[4].w;
        if(share<=0.) continue;
        float light=share*flashStretch(p,places[i].xyz,places[i+1].xyz,wide,near);
        o.light+=light;
        if(light>most) { most=light; o.to=near-p; }
    }
    o.away=max(1e-4,length(o.to)); o.to/=o.away;
    return o;
}
#endif
