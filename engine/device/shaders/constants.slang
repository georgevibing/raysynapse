struct Constants {
    Transform vp, previous, sun, inverseSun;
    float4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    float4 screen, filterData, bounce, temporal, clear, jitter;
    float4 reserved[4];
    float4 finishTone, finishBloom;
    float4 fog, optics;
    float4 probeLower, probeUpper, probeCenter, probeIrradiance[8];
    float4 occlusion; // Ambient occlusion: x strength or 0, zw field size. transport.slang, occlusionScale.
};
[[vk::binding(0,0)]] ConstantBuffer<Constants> frame : register(b0);
// Mirrors Finish::inspectsSurface. The mode is uniform across a draw.
bool inspectingMip() { return frame.finishBloom.y==7.; }
bool inspectingLayers() { return frame.finishBloom.y==8.; }
bool inspectingSurface() { return frame.finishBloom.y>=6.; }
float2 projectUV(float4 clip) {
    return clip.xy/max(1e-6,clip.w)*float2(.5,-.5)+.5;
}
