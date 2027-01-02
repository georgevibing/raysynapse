#ifdef RAY
#include "queries.slang"
#else
#include "bounce.slang"
// The single sun map on a surface. Bumps move its lookup from pixel to pixel, which would show as hatching in the
// highlight of a smooth coat above them. Such a coat uses the normal of the surface itself, and the sun fades out where
// that faces away, because bumps there would still receive leaked light.
float surfaceSun(Surface s,float coat,float3 position,float3 surface,bool front) {
#ifdef LOBES
    bool own=s.lobe.coatRough>=0 && coat>0;
    float3 n=own ? unit(surface)*(front?1.:-1.) : s.n;
    float open=sunVisibility(position,n);
    // The fade grows with the strength of the coat. Without a sun map nothing leaks.
    if(own && frame.filterData.w>=0) open*=lerp(1.,saturate(1+10*dot(n,frame.direction.xyz)),saturate(4*coat));
    return open;
#else
    return sunVisibility(position,s.n);
#endif
}
#endif

#ifdef PHOTOMETRIC
#ifdef SHADOW_PAGES
#include "shadow-pages.slang"
#endif
#ifdef LOBES
// Metres of hair in front of a pixel without a shadow map: a lock about ten times as thick as the mean free path of
// light, lit from outside.
float hairGuess(Lobes l,float3 n,float3 toLight) { return 10*l.hair*max(-l.outer*dot(n,toLight),0.); }
// Depth of hair that the sun crosses to a pixel, in units of MaterialLobes::hair.
float hairSun(Lobes l,float3 p,float3 n,float3 plane) {
    float3 toLight=frame.direction.xyz;
    float guess=hairGuess(l,n,toLight);
#ifdef SHADOW_PAGES
    if(!holds(PART_RARE) || shadowTable[4]!=0u) return hairPages(PAGE_SUN,p,plane,toLight,guess)/l.hair;
#endif
    return hairMap(p,plane,toLight,guess)/l.hair;
}
// The sun on a lobed surface, or on the far side of a thin one. `plane` is the side of the triangle
// that faces the viewer.
float lobeSun(Surface s,float coat,float3 position,float3 surface,float3 plane,bool front,bool far) {
    if(far) scatterFar(s.lobe,frame.direction.xyz,position,plane);
    else scatterReceiver(s.lobe,frame.direction.xyz,position,plane);
#ifdef SHADOW_PAGES
    if(!holds(PART_RARE) || shadowTable[4]!=0u)
        return holds(PART_SUN_PAGES)?pageVisibility(PAGE_SUN,position,plane,frame.direction.xyz)
                                    :fittedSun(position,plane,frame.direction.xyz);
#endif
    [branch] if(far || s.lobe.scatter>0) return sunVisibility(position,plane);
    return surfaceSun(s,coat,position,surface,front);
}
#endif
// Rays also reach a flat triangle that faces slightly away from a light, where the smooth surface it approximates does
// not. The share of the light that the smooth surface receives. 1 where the triangle itself faces the light.
float turned(float3 face,float3 between,float3 toLight) {
    return dot(face,toLight)*dot(face,between)>0.?1.:saturate(8.*dot(between,toLight));
}
#include "lights.slang"
// Visibility of the sun from contact-shadows.slang. `steep` is the change of depth to the next pixel. Glass and thin
// lines write no depth, so the value there belongs to a surface behind them.
uint contactPixel(float3 clip) { return uint(frame.contact.x)+uint(clip.y)*uint(frame.contact.y)+uint(clip.x); }
bool contactOwn(uint word,float3 clip,float steep) {
    return abs(asfloat(word&0xffffff00u)-clip.z)<=2.*steep+1e-4*clip.z;
}
float sunContact(float3 clip,float steep) {
    if(!holds(PART_CONTACT) || frame.contact.z<=0.) return 1.;
    uint word=lightSet[contactPixel(clip)];
    return contactOwn(word,clip,steep)?1.-frame.contact.z*(1.-float(word&255u)/255.):1.;
}
// Ray-traced visibility of the sun, or -1 where the shadow map is needed: without rays, and behind the surface that
// wrote the depth.
float sunRays(float3 clip,float steep,float3 face,float3 between) {
#ifdef RAY_SHADOWS
    if(frame.rays.x>0.) {
        uint word=lightSet[contactPixel(clip)];
        if(contactOwn(word,clip,steep)) return float(word&255u)/255.*turned(face,between,frame.direction.xyz);
    }
#endif
    return -1.;
}
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
// The same for lamps, once before localLights. lampContact in lights.slang reads the result.
void lampContacts(float3 clip,float steep,float3 between) {
    if(!holds(PART_CONTACT_LAMPS) || frame.contact.w<=0.) return;
    uint pixel=contactPixel(clip);
    if(!contactOwn(lightSet[pixel],clip,steep)) return;
    uint shades=lightSet[pixel+uint(frame.contact.y)*uint(frame.contact.w)];
#ifdef RAY_SHADOWS
    if(frame.rays.y>0.) {
        lampRays=true;
        lampSmooth=between;
        lampDark=frame.contactStrengths*(1.-float4(uint4(shades,shades>>8u,shades>>16u,shades>>24u)&255u)/255.);
        lampKeep=frame.rays.z>0.?float4(1.):1.-frame.contactStrengths;
        return;
    }
#endif
    // One to eight set bits for each lamp. None where no line covers the pixel.
    float4 steps=float4(uint4(countbits(shades&255u),countbits(shades>>8u&255u),countbits(shades>>16u&255u),countbits(shades>>24u)));
    lampDark=frame.contactStrengths*select(steps>0.,(8.-steps)/7.,0.);
}
#endif
#if (defined(MATERIAL) || defined(LOBES)) && !defined(DIFFUSE_GRID) && defined(REFLECT)
#define MATERIAL_PATCHES 1
#endif
#if defined(DIFFUSE_GRID) || defined(OCCLUSION)
#define POINT_READ 1
#include "points.slang"
#endif
#if defined(INDIRECT_SURFACES) || defined(MATERIAL_PATCHES)
#include "indirect.slang"
#elif defined(DIFFUSE_GRID)
#include "diffuse-grid.slang"
#endif
#include "environment.slang"
[[vk::binding(6,0)]] Texture2D<float4> irradianceAtlas : register(t1,space1);
#endif
