struct Constants {
    Transform vp, previous, sun, inverseSun;
    float4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    float4 screen, filterData, bounce, temporal, clear, jitter;
    float4 reserved[4];
    float4 finishTone, finishBloom;
    float4 fog, optics;
    float4 probeLower, probeUpper, probeCenter, probeIrradiance[8];
};
[[vk::binding(0,0)]] ConstantBuffer<Constants> frame : register(b0);
// Mirrors Finish::shadedNormals. The mode is uniform across a draw.
bool inspectingNormals() { return frame.finishBloom.y==6.; }
float2 projectUV(float4 clip) {
    return clip.xy/max(1e-6,clip.w)*float2(.5,-.5)+.5;
}
