#ifndef RAYSYNAPSE_PARTICLE_CURVE_SLANG
#define RAYSYNAPSE_PARTICLE_CURVE_SLANG

// Caller-owned draw or simulation input, with no global bindings.
// header.x is the key count, then pairs of (time, scale, 0, 0) and RGBA.
struct ParticleCurve {
    float4 header;
    float4 keys[32];
};

struct ParticleAppearance {
    float radius;
    float4 color;
};

// Supply validated, strictly increasing key times and a normalized age.
// Interpolate linear RGB and straight alpha. Hold before/after the end keys.
ParticleAppearance sampleParticleCurve(ParticleCurve curve, float time, float radius) {
    ParticleAppearance result;
    result.radius = radius;
    result.color = float4(1.);
    uint count = uint(clamp(curve.header.x, 0., 16.));
    if (count == 0u) return result;
    float2 left = curve.keys[0].xy;
    float4 tint = curve.keys[1];
    [loop] for (uint i = 1u; i < count && time > left.x; ++i) {
        float2 right = curve.keys[2u*i].xy;
        float4 next = curve.keys[2u*i+1u];
        if (time <= right.x) {
            float u = (time-left.x)/(right.x-left.x);
            left.y = lerp(left.y, right.y, u);
            tint = lerp(tint, next, u);
            break;
        }
        left = right;
        tint = next;
    }
    result.radius = radius * left.y;
    result.color = tint;
    return result;
}
#endif
