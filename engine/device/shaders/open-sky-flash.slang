// The light of lightning on whatever it falls. It comes from straight stretches of its channel: three in the cloud and
// one from the cloud to the ground. `places`: their ends in kilometres, as gpu::detail::FlashPlaces in
// engine/device/open-sky-bolt.hpp says. All results are for a flash of one unit, so that the picture can follow its light
// in time: multiply them by FlashPlaces::color.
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
// The mean of that over the part from s0 to s1 of the ray p+s*d, for steps that are longer than the bright part around the
// channel is wide. away: how close the ray comes to it there.
float flashAlong(float3 p,float3 d,float s0,float s1,float3 a,float3 b,float wide,out float away) {
    float3 v=b-a, to=a-p; float size=max(1e-3,length(v)); v/=size;
    float c=dot(d,v), slant=max(.02,1.-c*c), x=dot(to,d), y=dot(to,v), closest=(x-c*y)/slant;
    float beside=sqrt(max(0.,dot(to,to)-(x*x-2.*c*x*y+y*y)/slant)+wide); slant=sqrt(slant);
    float s=clamp(closest,s0,s1), along=dot(p+d*s-a,v), l=slant*(s0-closest)/beside, r=slant*(s1-closest)/beside;
    away=beside*sqrt(1.+slant*slant*(s-closest)*(s-closest)/(beside*beside));
    float sum=sign(r)*log(abs(r)+sqrt(r*r+1.))-sign(l)*log(abs(l)+sqrt(l*l+1.));
    return (atan((size-along)/away)+atan(along/away))/size*sum/(slant*max(1e-4,s1-s0));
}
// Light that the four stretches bring to p, and the mean direction and distance from where it comes.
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
// Thousands of lux on a face with the normal n, for each unit of FlashPlaces::color. cloud: what the cloud lets through
// of the part that shines in it. That part arrives from the whole underside, so it knows no direction.
float flashOnGround(float3 p,float3 n,float4 places[6],float cloud) {
    float light=0.; float3 near;
    if(places[4].w>0.) {
        // The upper part of the channel lights level ground most.
        [unroll] for(int k=0;k<3;++k) {
            float3 a=lerp(places[4].xyz,places[5].xyz,k/3.), b=lerp(places[4].xyz,places[5].xyz,(k+1)/3.);
            float mean=flashStretch(p,a,b,1e-4,near); float3 to=.5*(a+b)-p;
            light+=places[4].w/3.*mean*max(0.,dot(n,normalize(to)));
        }
    }
    [unroll] for(int k=0;k<3;++k) if(places[0].w>0.) light+=places[0].w*flashStretch(p,places[k].xyz,places[k+1].xyz,1.,near)*cloud*(.6+.4*n.y);
    return light*places[2].w;
}
#endif
