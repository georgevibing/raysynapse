// SPDX-License-Identifier: MIT
// The scene occupies the top-left rectangle of display-size attachments.
// Make contiguous, render-size inputs for the unmodified FSR 2.2.1 backend.
Texture2D<float4> scene : register(t0);
Texture2D<float4> velocity : register(t1);
Texture2D<float> depth : register(t2);
RWTexture2D<float4> colorInput : register(u0);
RWTexture2D<float2> motionInput : register(u1);
RWTexture2D<float> depthInput : register(u2);
cbuffer Conversion : register(b0) {
    uint2 size;
    float nearZ;
    float farZ;
    float3 clearColor;
    float storageScale;
};

[numthreads(8, 8, 1)]
void prepare(uint3 id : SV_DispatchThreadID) {
    uint2 p = id.xy;
    if (any(p >= size)) return;
    float4 value = scene[p];
    float4 movement = velocity[p];
    float3 radiance = value.rgb / storageScale;
    if (movement.w == 0) radiance += clearColor * (1 - value.a);
    colorInput[p] = float4(radiance, 1);
    motionInput[p] = movement.xy; // previous UV minus current, already jitter-free
    float z = depth[p];
    // FSR inverts perspective device depth. Re-encode orthographic Z using
    // the same axial distance and near/far planes without moving a sample.
    if (nearZ > 0) z = farZ * z / (nearZ + (farZ - nearZ) * z);
    depthInput[p] = z;
}
