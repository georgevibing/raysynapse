// The vendor owns RGB reconstruction. The renderer restores physical axial
// depth for the existing output readers; masks use the scene's valid rectangle.
struct VendorConstants {
    uint2 renderSize, outputSize;
    float2 depthTransform, jitter;
    uint invertedDepth;
    uint3 padding;
};
ConstantBuffer<VendorConstants> parameters : register(b0);
Texture2D<float> sceneDepth : register(t0);
Texture2D<float2> packedMasks : register(t1);
RWTexture2D<float> reactive : register(u0);
RWTexture2D<float> composition : register(u1);
RWTexture2D<float> unitExposure : register(u2);

[numthreads(8, 8, 1)]
void masks(uint3 p : SV_DispatchThreadID) {
    if (any(p.xy >= parameters.renderSize)) return;
    float2 value = packedMasks.Load(int3(p.xy, 0));
    if (parameters.padding.x != 0u) {
        reactive[p.xy] = max(value.x, value.y);
        return;
    }
    reactive[p.xy] = value.x;
    composition[p.xy] = value.y;
}

float4 physicalDepth(float4 position : SV_Position) : SV_Target0 {
    int2 source = clamp(int2(floor(position.xy * float2(parameters.renderSize) / float2(parameters.outputSize) + parameters.jitter)),
                        int2(0, 0), int2(parameters.renderSize) - 1);
    float d = sceneDepth.Load(int3(source, 0));
    float axial = 0.;
    if (d != (parameters.invertedDepth != 0u ? 0. : 1.)) {
        float z = parameters.depthTransform.y / (d - parameters.depthTransform.x);
        axial = isfinite(z) ? clamp(z, 0., 65504.) : 65504.;
    }
    return float4(0., 0., 0., axial);
}

[numthreads(1, 1, 1)]
void exposure(uint3 p : SV_DispatchThreadID) { unitExposure[uint2(0, 0)] = 1.; }
