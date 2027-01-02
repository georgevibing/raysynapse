// Run once per covered sample. Each invocation writes just its own
// colour and depth, including where two triangles cross inside a pixel.
float2 sampleOffset(uint k) {
    return (k == 0 ? float2(-1, -3) : k == 1 ? float2(3, -1) :
            k == 2 ? float2(-3, 1) : float2(1, 3)) * .125;
}

// Interpolate the numerators and reciprocal clip W linearly, then
// divide at the sample. Evaluate gradients before any discard.
float4 atSample(float4 value, float2 offset) {
    return value + offset.x * ddx(value) + offset.y * ddy(value);
}

float4 cutoutColor(Instance a, float2 uv, float4 tint) {
    uint w, h;
    albedo.GetDimensions(w, h);
    float2 size = float2(w, h);
    // Gather at the centre of the bilinear cell. Premultiply each
    // texel before interpolation so hidden colours cannot leak in.
    float2 texel = uv * size - .5;
    float2 f = frac(texel);
    float2 cell = (floor(texel) + 1.) / size;
    float4 weights = float4(1. - f.x, f.x, f.x, 1. - f.x) *
                     float4(f.y, f.y, 1. - f.y, 1. - f.y);
    float4 alpha = albedo.GatherAlpha(wrap, cell) * weights;
    float opacity = dot(alpha, float4(1.));
    if (opacity * saturate(tint.a) * a.base.a < a.surface.w) discard;
    float3 pigment = float3(dot(alpha, albedo.GatherRed(wrap, cell)),
                            dot(alpha, albedo.GatherGreen(wrap, cell)),
                            dot(alpha, albedo.GatherBlue(wrap, cell)));
    return float4(pigment * (tint.rgb * a.base.rgb / max(opacity, 1e-14)), 1.);
}
