// Linear radiance and transmission for a constant source per metre. The
// source stays independent of extinction, including in an optically thin gas.
float4 emittingSegment(float3 source, float extinction, float distanceMetres) {
    float depth = extinction * distanceMetres;
    float t = exp(-depth);
    float weight = depth < .01
        ? distanceMetres * (1. - depth * (.5 - depth * (1./6. - depth / 24.)))
        : (1. - t) / max(1.e-30, extinction);
    return float4(source * weight, t);
}

float4 accumulateSegment(float4 front, float4 behind) {
    return float4(front.rgb + front.w * behind.rgb, front.w * behind.w);
}
