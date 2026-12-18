// Host layout, limits and CPU reference: ../cull.hpp. One thread per opaque
// command. A culled command keeps its slot with zero instances.
#include "types.slang"

struct Params {
    Transform vp;
    uint4 info;  // command count, words per command, layout flags, instance count
    float4 tune; // x relative clip-space tolerance
};
[[vk::binding(0,0)]] ConstantBuffer<Params> params : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<Instance> instances : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<float4> bounds : register(t1);
[[vk::binding(3,0)]] StructuredBuffer<uint4> commands : register(t2);
[[vk::binding(4,0)]] RWStructuredBuffer<uint> args : register(u0);

static const uint ROOT_ID = 1u;
static const uint FIRST_INSTANCE_ID = 2u;

// Shader compilers may assume floats are never NaN or infinite. Test the bits.
bool finite(float4 v) {
    return all((asuint(v) & uint4(0x7f800000u)) != uint4(0x7f800000u));
}
// The vertex shader drops world w. Keep any projective or non-finite world.
bool affine(Transform m) {
    uint3 row = asuint(float3(m.x.w, m.y.w, m.z.w)) & uint3(0x7fffffffu);
    return all(row == uint3(0u)) && asuint(m.w.w) == 0x3f800000u;
}

// Reject only when all corners are finite and fail one homogeneous plane.
bool visible(Transform world, float4 lo, float4 hi) {
    if (lo.w > .5 || !affine(world)) return true;
    float tolerance = params.tune.x;
    uint outside = 63u;
    [unroll] for (uint i = 0u; i < 8u; ++i) {
        float3 p = float3((i & 1u) != 0u ? hi.x : lo.x, (i & 2u) != 0u ? hi.y : lo.y,
                          (i & 4u) != 0u ? hi.z : lo.z);
        float3 w = world.apply(float4(p, 1.)).xyz;
        float4 c = params.vp.apply(float4(w, 1.));
        if (!finite(c)) return true;
        float m = tolerance * (abs(c.x) + abs(c.y) + abs(c.z) + abs(c.w));
        uint bits = 0u;
        if (c.x < -c.w - m) bits |= 1u;
        if (c.x > c.w + m) bits |= 2u;
        if (c.y < -c.w - m) bits |= 4u;
        if (c.y > c.w + m) bits |= 8u;
        if (c.z < -m) bits |= 16u; // Clip depth is 0 <= z <= w on both backends.
        if (c.z > c.w + m) bits |= 32u;
        outside &= bits;
    }
    return outside == 0u;
}

[numthreads(64,1,1)]
void cullMain(uint3 thread : SV_DispatchThreadID) {
    uint index = thread.x;
    if (index >= params.info.x) return;
    uint4 c = commands[index]; // first draw ID, instances, first index, index count
    uint total = params.info.w;
    bool keep = c.x >= total || c.y > total - c.x;
    [loop] for (uint j = 0u; j < c.y && !keep; ++j) {
        uint id = c.x + j;
        keep = visible(instances[id].world, bounds[2u * id], bounds[2u * id + 1u]);
    }
    uint at = index * params.info.y;
    if ((params.info.z & ROOT_ID) != 0u) {
        args[at] = c.x;
        at += 1u;
    }
    args[at] = c.w;
    args[at + 1u] = keep ? c.y : 0u;
    args[at + 2u] = c.z;
    args[at + 3u] = 0u;
    args[at + 4u] = (params.info.z & FIRST_INSTANCE_ID) != 0u ? c.x : 0u;
}
