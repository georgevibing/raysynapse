// The light of a bolt of lightning on a surface, for the camera programs. The channel below the cloud stands in the head of
// the map of cloud shadow, as gpu::detail::FlashHead in raysynapse/device/open-sky-bolt.hpp:
//   0 its colour at one metre, and how much the air takes in a metre   2 its upper end, and 1 while it shines   4 where it strikes
// What rain, haze and the cloud send on comes with the light of the sky, see open-sky-flash-light.slang. In a browser this is
// PART_FLASH, so only the frames of a bolt have it in their programs. Include it after weather-surface.slang.

// Whether a bolt is active. A browser compiles this part only for such frames. Elsewhere nothing more is read without
// one.
bool airFlashes() {
// The native Vulkan pipeline is shared between storm and clear frames.
#if defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    return holds(PART_FLASH);
#else
    if((fogVolume[0].x&4u)==0u) return false;
    return fogVolume[airPart(AIR_CLOUDS)+FLASH_AT+3u].y!=0u;
#endif
}
float3 flashPlace(uint at) { return float3(asfloat(fogVolume[at]),asfloat(fogVolume[at+1u].x)); }
// Radiance of a matte white surface. n: normal. face: the normal without bumps.
float3 airFlash(float3 p,float3 n,float3 face) {
    uint at=airPart(AIR_CLOUDS)+FLASH_AT;
    float2 more=asfloat(fogVolume[at+1u]);
    float3 base=flashPlace(at+2u), foot=flashPlace(at+4u);
    // Terrain or an object in front hides the lower part of the channel. The rest is treated as a straight line.
    float open=1.;
    [branch] if(holds(PART_WEATHER) && airHas(AIR_SHELTER)) open=flashOpen(airPart(AIR_SHELTER)+FLASH_SHADE,p+face*.6);
    float3 a=lerp(base,foot,open)-p, v=base-p-a; float size=max(1.,length(v)); v/=size;
    float along=dot(a,v), end=along+size, wide=max(0.,dot(a,a)-along*along)+100.;
    float r0=sqrt(wide+along*along), r1=sqrt(wide+end*end);
    float light=max(0.,dot(n,(a-along*v)*((end/r1-along/r0)/wide)+v*(1./r0-1./r1)))/size;
    return float3(asfloat(fogVolume[at]),more.x)*(light*open*exp(-more.y*sqrt(wide))/PI);
}
