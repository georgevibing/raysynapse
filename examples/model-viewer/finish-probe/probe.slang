// Test-only consumer of the production four-sample resolve. A separate raster pass
// writes opaque rgba16float scene and motion attachments, one tag per MSAA lane.
struct ProbeParams {
    float4 screen; // .xy dimensions, .z diagnostic mode
    float4 finishTone;
    float4 finishBloom;
    float4 ambientExposure;
    float4 clear;
    float4 reserved[2];
};
[[vk::binding(0,0)]] ConstantBuffer<ProbeParams> frame : register(b0);
[[vk::binding(1,0)]] Texture2DMS<float4,4> sceneColor : register(t0);
[[vk::binding(2,0)]] Texture2DMS<float4,4> motion : register(t1);
[[vk::binding(3,0)]] RWStructuredBuffer<float4> outLinear : register(u0);
[[vk::binding(4,0)]] RWStructuredBuffer<uint4> outDisabled : register(u1);
[[vk::binding(5,0)]] RWStructuredBuffer<uint4> outFinished : register(u2);
[[vk::binding(6,0)]] RWStructuredBuffer<float4> outBloom : register(u3);

#include "engine/device/shaders/display.slang"
#include "resolve-probe.generated.slang"

uint3 encodeUnorm8(float3 rgb) {
    return uint3(floor(saturate(rgb) * 255.f + .5f));
}

[numthreads(8, 8, 1)]
void csProbe(uint3 thread : SV_DispatchThreadID) {
    uint width = uint(frame.screen.x);
    uint height = uint(frame.screen.y);
    if (thread.x >= width || thread.y >= height) return;
    uint index = thread.y * width + thread.x;
    int2 pixel = int2(thread.xy);
    float3 value = readScene(pixel).rgb;
    // Keep an independently checked witness that all four samples were rasterized.
    uint tag = 0;
    [unroll] for (int k = 0; k < 4; k++)
        tag |= uint(motion.Load(pixel,k).w) << (4 * k);
    float3 bloom = opticalBloom(pixel,value);
    if (frame.screen.z == 2.f) {
        // Store the production result, the alternative and a directly observed
        // coverage mask. Achromatic input, unity exposure, no temporal feedback.
        uint mask = 0;
        [unroll] for (int k = 0; k < 4; k++)
            if (sceneColor.Load(pixel,k).r > 0) mask |= 1u << k;
        float extracted = 0;
        for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) {
            int2 q = int2(bloomIndex(pixel.x+x,int(width)), bloomIndex(pixel.y+y,int(height)));
            float weight = bloomWeight(x) * bloomWeight(y) * .25f;
            [unroll] for (int i = 0; i < 4; ++i) {
                float c = sceneColor.Load(q,i).r;
                extracted += weight * c * bloomGain(c);
            }
        }
        bloom = float3(bloom.r, extracted, float(mask));
    }
    outBloom[index] = float4(bloom, float(tag));
    if (frame.screen.z == 0.f) {
        outLinear[index] = float4(value, float(tag));
        outDisabled[index] = uint4(encodeUnorm8(probeDisabled(value)), 255u);
        outFinished[index] = uint4(encodeUnorm8(probeFinished(pixel,value)), 255u);
    }
}
