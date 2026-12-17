// The C++ side stores column vectors. Explicit columns keep storage buffer layouts
// identical across DXIL and WGSL, including inverse transpose and previous transforms.
struct Transform {
    float4 x, y, z, w;
    float4 apply(float4 v) { return x * v.x + y * v.y + z * v.z + w * v.w; }
};
struct Instance {
    Transform world, normal, previous;
    float4 base, emissive, surface, detail;
};
struct Input {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float4 tangent : TANGENT;
    float4 color : COLOR0;
};
