#include "resolve-input.slang"
#include "scene-query.slang"

#ifdef FOUR_SAMPLES
static const uint resolveSamples=4u;
#else
static const uint resolveSamples=1u;
#endif

// Positive axial depth and pre-exposed scene RGB before the background.
// Every sample of a mixed edge is available to the application.
float resolveDepth(int2 p,uint sampleIndex) {
    p=clamp(p,int2(0),int2(frame.screen.xy)-1);
#ifdef FOUR_SAMPLES
    return motion.Load(p,min(sampleIndex,3u)).w;
#else
    return sceneDepthAt(p);
#endif
}
float4 resolveColor(int2 p,uint sampleIndex) {
    p=clamp(p,int2(0),int2(frame.screen.xy)-1);
#ifdef FOUR_SAMPLES
    float4 c=sceneColor.Load(p,min(sampleIndex,3u));
#else
    float4 c=sceneColor.Load(int3(p,0));
#endif
    return float4(sceneUnits(c.rgb),c.a);
}
// Fast path for a known in-bounds pixel and a sample below resolveSamples.
#ifdef FOUR_SAMPLES
#define resolveSampleDepth(p,i) motion.Load(p,i).w
#define resolveSampleRGB(p,i) sceneUnits(sceneColor.Load(p,i).rgb)
#else
#define resolveSampleDepth(p,i) sceneDepthAt(p)
#define resolveSampleRGB(p,i) sceneStoredAt(p)
#endif
#include "resolve-user.slang"
