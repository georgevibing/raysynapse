// Light of a flash of lightning on matte surfaces besides its channel, as part of the light of the sky: rain and haze
// around the camera, the underside of the cloud, and for mirrors the channel. It is added after the temporal blend of
// that light, so it has no delay and no trail.
#include "open-sky-flash.slang"
// Mirrors gpu::detail::FlashSky in raysynapse/device/open-sky-bolt.hpp. All 0 without a flash.
struct FlashSky {
    float4 color;  // As the atlas has it. w: extinction of the air per metre.
    float4 lit[3]; // Ends of two stretches in the cloud, in metres from the camera. w: share of the light in the cloud,
                   // share that rain and haze scatter, and their reach in metres.
    float4 base;   // The end of the third one, where the channel leaves the cloud. w: share of the channel.
    float4 foot;   // Where it strikes.
    float4 matte;  // Irradiance of matte surfaces over pi, as a mean and one slope for each axis.
};
// Light of one stretch on the underside of the cloud, toward `way` along the ground. From far away the lit place is a
// stripe thinner than a texel, so this is the mean between `reach.x` and `reach.y` metres there: 1.7 degrees to either
// side of the requested height.
static const float FLASH_SIDE=.03;
float flashUnder(float2 way,float2 reach,float3 a,float3 b,float low,float loss) {
    float deep=max(300.,.5*(a.y+b.y)-low); float2 c=.5*(a.xz+b.xz); float along=dot(c,way), side=c.x*way.y-c.y*way.x;
    float s=deep*deep+side*side, best=clamp(along,reach.x,reach.y), far=low*low+best*best; float2 e=reach-along; e/=sqrt(s+e*e);
    return deep/s*(e.y-e.x)*low/(2.*FLASH_SIDE*far)*exp(-loss*sqrt(far));
}
// The light of one stretch in the rain along the way toward d. `away` is an output of flashAlong, so that call
// stands in a statement of its own.
float flashPart(FlashSky f,float3 d,float3 a,float3 b,float wide) {
    float away; float light=flashAlong(0.,d,0.,f.lit[2].w,a,b,wide,away);
    return light*exp(-f.color.w*away);
}
// Light of the sky toward d without the channel itself. Mirrors flashDome in open-sky-bolt.hpp.
float flashDome(FlashSky f,float3 d) {
    float up=saturate(4.*d.y+.5), cloud=f.lit[0].w/3., low=f.base.y;
    if(up<=0.) return 0.;
    float light=f.base.w*flashPart(f,d,f.base.xyz,f.foot.xyz,1e4);
    light+=cloud*(flashPart(f,d,f.lit[0].xyz,f.lit[1].xyz,1e6)+flashPart(f,d,f.lit[1].xyz,f.lit[2].xyz,1e6)+flashPart(f,d,f.lit[2].xyz,f.base.xyz,1e6));
    light*=f.lit[1].w;
    if(low>0.) {
        float flat=length(d.xz), run=flat/max(.001,d.y); float2 way=flat>1e-4 ? d.xz/flat : float2(1,0);
        float2 reach=low*float2((run-FLASH_SIDE)/(1.+run*FLASH_SIDE),min(1000.,(run+FLASH_SIDE)/max(1e-4,1.-run*FLASH_SIDE)));
        light+=cloud/(2.*SKY_PI)*(flashUnder(way,reach,f.lit[0].xyz,f.lit[1].xyz,low,f.color.w)+flashUnder(way,reach,f.lit[1].xyz,f.lit[2].xyz,low,f.color.w)
                                 +flashUnder(way,reach,f.lit[2].xyz,f.base.xyz,low,f.color.w));
    }
    return light*up;
}
// The channel in a mirror whose highlight has the width `a`, the square of its roughness: the radiance of a line is
// constant for each radian that the eye sees, and the highlight is integrated over the angle along it.
float flashShine(FlashSky f,float3 d,float a) {
    float3 v=f.base.xyz-f.foot.xyz; float size=max(1.,length(v)); v/=size;
    float along=dot(f.foot.xyz,v); float3 out=f.foot.xyz-along*v; float beside=length(out)+10.;
    out/=max(1.,length(out)); float3 side=cross(out,v);
    float turn=atan2(dot(d,v),dot(d,out)), off=asin(clamp(dot(d,side),-1.,1.)), wide=4.*a*a, b2=wide+off*off, b=sqrt(b2);
    float2 end=atan(float2(along,along+size)/beside)-turn;
    float2 sum=end/(2.*b2*(b2+end*end))+atan(end/b)/(2.*b2*b);
    return f.base.w*exp(-f.color.w*beside)/(size*beside)*wide*(sum.y-sum.x)/SKY_PI;
}
// For one direction of the atlas. `rough`: 0 to 1 for the ten widths of a highlight, 2 for the irradiance of a matte
// surface over pi.
float3 flashSky(FlashSky f,float3 d,float rough) {
    float matte=max(0.,f.matte.x+dot(f.matte.yzw,d));
    if(rough>1.) return f.color.rgb*matte;
    // The reflection uses a straight line while the visible channel is irregular. A minimum roughness hides the
    // difference in still water.
    float a=rough*rough;
    return f.color.rgb*(lerp(flashDome(f,d),matte,a)+flashShine(f,d,max(.06,a)));
}
