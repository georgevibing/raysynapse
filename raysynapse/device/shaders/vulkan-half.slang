#ifndef RAYSYNAPSE_VULKAN_HALF_INCLUDED
#define RAYSYNAPSE_VULKAN_HALF_INCLUDED
// Slang lowers f16tof32 and f32tof16 to 16-bit arithmetic. Packed storage in the
// stock camera needs neither shaderFloat16 nor shaderInt16 with these SPIR-V operations.
float unpackLowHalf(uint word) {
    float2 pair=spirv_asm { result:$$float2 = OpExtInst glsl450 UnpackHalf2x16 $word; };
    return pair.x;
}
uint packLowHalf(float value) {
    float2 pair=float2(value,0.);
    return spirv_asm { result:$$uint = OpExtInst glsl450 PackHalf2x16 $pair; };
}
vector<float,N> unpackLowHalf<let N:int>(vector<uint,N> word) {
    vector<float,N> result;
    [unroll] for(int i=0;i<N;++i) result[i]=unpackLowHalf(word[i]);
    return result;
}
vector<uint,N> packLowHalf<let N:int>(vector<float,N> value) {
    vector<uint,N> result;
    [unroll] for(int i=0;i<N;++i) result[i]=packLowHalf(value[i]);
    return result;
}
#define f16tof32 unpackLowHalf
#define f32tof16 packLowHalf
#endif
