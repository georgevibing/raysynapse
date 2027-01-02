#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
#include "vulkan-half.slang"
#endif

// The nearest 16-bit float to a value, one half of a value stored in two such texels. The other half is value -
// halfPart(value). Expects at most 65504 on either side of 0.
float3 halfPart(float3 value) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    // A driver may fold unpacking after packing into the value itself, which makes the other half 0. Round to the
    // spacing of 16-bit floats instead.
    float3 spacing=max(asfloat(asuint(abs(value))&0x7f800000u),1./16384.)/1024.;
    return round(value/spacing)*spacing;
#else
    return f16tof32(f32tof16(value));
#endif
}

// The C++ side stores column vectors. Explicit columns keep storage buffer layouts
// identical across DXIL, WGSL and SPIR-V, including inverse transpose and previous transforms.
struct Transform {
    float4 x, y, z, w;
    float4 apply(float4 v) { return x * v.x + y * v.y + z * v.z + w * v.w; }
};
struct Instance {
    Transform world, normal, previous;
    float4 base, emissive, surface, detail;
};
// DrawStyle::layers. The sign of this value is DrawStyle::reflects.
uint lightLayers(Instance a) { return uint(abs(a.emissive.w))&0xffffu; }
// DrawStyle::cutaway, the bit above the layers.
bool cutsAway(Instance a) { return (uint(abs(a.emissive.w))&65536u)!=0u; }
// The draw belongs to Scene::deform: a skinned body or another one that changes its shape. The bit above that.
bool bends(Instance a) { return (uint(abs(a.emissive.w))&131072u)!=0u; }
bool weathers(Instance a) { return (uint(abs(a.emissive.w))&262144u)==0u; }
// Material::wetting, the two bits above that: 0 automatic, 1 sealed, 2 porous, 3 foliage.
uint wettingOf(Instance a) { return (uint(abs(a.emissive.w))>>19u)&3u; }
// The same as shares of automatic, sealed, porous and foliage, so that parts of one surface blend by weight.
float4 wettingShares(uint wetting) { return float4(uint4(wetting)==uint4(0u,1u,2u,3u)); }
// `word` is zero or one more than the layers the sun excludes. See gpu::detail::layerWord.
bool sunReaches(float word,Instance a) { return word<=1. || (lightLayers(a)&~(uint(word)-1u))!=0u; }
#ifdef CLUSTERS // Read from buffers. The WGSL target treats every semantic as a vertex attribute.
struct Input {
    float3 position,normal;
    float2 uv;
    float4 tangent,color;
    bool posed;    // Skinned by joints, with a vertex colour of its own, which a posed vertex does not have.
    float3 before; // Skinned position of the previous frame.
};
#else
struct Input {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float4 tangent : TANGENT;
    float4 color : COLOR0;
};
#endif
