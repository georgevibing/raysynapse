// Standalone current-frame controls. See ../occlusion.hpp for the ABI and bounds.
// The host validates buffer lengths and writes one immutable parameter block per dispatch.
// Supply reversed depth in row-major, sample-interleaved order. No previous-frame inference.
struct OcclusionParams {
    uint4 target;  // width, height, samples, output level
    uint4 control; // box count, view token, depth token, caster
    float4 lens;   // focal lengths in pixels, near, far
    float4 guard;  // principal point, extra pixels, extra depth
};
struct OcclusionBox {
    float4 minimum, maximum;
};
[[vk::binding(0,0)]] ConstantBuffer<OcclusionParams> params : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float> samples : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<OcclusionBox> boxes : register(t1);
[[vk::binding(3,0)]] RWStructuredBuffer<float> pyramid : register(u0);
[[vk::binding(4,0)]] RWStructuredBuffer<uint> rejected : register(u1);

bool normalOrZero(float x) {
    uint bits = asuint(x) & 0x7fffffffu;
    return bits == 0u || (bits >= 0x00800000u && bits < 0x7f800000u);
}
float safeDepth(float x) {
    uint bits = asuint(x);
    return bits >= 0x00800000u && bits <= 0x3f800000u ? x : 0.;
}
bool validTarget() {
    uint3 t = params.target.xyz;
    return t.x > 0u && t.y > 0u && t.x <= 16384u && t.y <= 16384u &&
           (t.z == 1u || t.z == 4u);
}
bool validCamera() {
    uint4 c = params.control;
    if (!validTarget() || c.y == 0u || c.y != c.z || c.w != 0u) return false;
    float4 l = params.lens, g = params.guard;
    [unroll] for (uint j = 0u; j < 4u; ++j)
        if (!normalOrZero(l[j]) || !normalOrZero(g[j])) return false;
    return l.x >= 1.e-6 && l.x <= 1.e8 && l.y >= 1.e-6 && l.y <= 1.e8 &&
           l.z >= 1.e-6 && l.z < l.w && l.w <= 1.e12 &&
           g.x >= 0. && g.x <= float(params.target.x) && g.y >= 0. && g.y <= float(params.target.y) &&
           g.z >= 0. && g.z <= 16384. && g.w >= 0. && g.w < 1.;
}

// One dispatch per level with a write-to-read dependency between dispatches.
// Never sample outside a resource. Missing children behave like cleared depth.
[numthreads(8,8,1)]
void reduceMain(uint3 id : SV_DispatchThreadID) {
    if (!validTarget() || id.z != 0u || params.target.w > 12u) return;
    uint2 inputSize = params.target.xy;
    uint2 outputSize = (inputSize + 3u) / 4u;
    uint inputOffset = 0u, outputOffset = 0u;
    for (uint i = 0u; i < params.target.w; ++i) {
        if (all(outputSize == uint2(1u))) return;
        inputOffset = outputOffset;
        inputSize = outputSize;
        outputOffset += inputSize.x * inputSize.y;
        outputSize = (inputSize + 1u) / 2u;
    }
    if (any(id.xy >= outputSize)) return;
    uint side = params.target.w == 0u ? 4u : 2u;
    uint2 start = side * id.xy;
    float farthest = 0.;
    if (all(start + side <= inputSize)) {
        farthest = 1.;
        for (uint y = 0u; y < side; ++y)
            for (uint x = 0u; x < side; ++x) {
                uint index = inputOffset + (start.y + y) * inputSize.x + start.x + x;
                if (params.target.w == 0u) {
                    for (uint s = 0u; s < params.target.z; ++s)
                        farthest = min(farthest, safeDepth(samples[index * params.target.z + s]));
                } else {
                    farthest = min(farthest, safeDepth(pyramid[index]));
                }
            }
    }
    pyramid[outputOffset + id.y * outputSize.x + id.x] = farthest;
}

bool occluded(OcclusionBox box) {
    if (!validCamera()) return false;
    float3 a = box.minimum.xyz, b = box.maximum.xyz;
    [unroll] for (uint i = 0u; i < 3u; ++i)
        if (!normalOrZero(a[i]) || !normalOrZero(b[i]) || a[i] > b[i] ||
            a[i] < -1.e12 || b[i] > 1.e12) return false;
    if (a.z <= params.lens.z || b.z >= params.lens.w) return false;

    // Project the whole signed interval on both axes. Positive view Y is up.
    uint2 lo = uint2(0u), hi = uint2(0u);
    float pad = 1. + params.guard.z;
    [unroll] for (uint axis = 0u; axis < 2u; ++axis) {
        float m = axis == 0u ? a.x : -b.y;
        float n = axis == 0u ? b.x : -a.y;
        float left = params.guard[axis] + m / (m < 0. ? a.z : b.z) * params.lens[axis] - pad;
        float right = params.guard[axis] + n / (n > 0. ? a.z : b.z) * params.lens[axis] + pad;
        if (!(left > 0. && left <= right && right < float(params.target[axis]))) return false;
        lo[axis] = uint(left) / 4u;
        hi[axis] = uint(right) / 4u;
    }
    uint2 size = (params.target.xy + 3u) / 4u;
    uint offset = 0u;
    while (any(hi - lo > uint2(1u))) {
        lo /= 2u;
        hi /= 2u;
        offset += size.x * size.y;
        size = (size + 1u) / 2u;
    }
    // near/z bounds finite reversed-Z from above. Strict inequality preserves ties.
    float nearest = (params.lens.z / a.z) * (1. + 0.00000762939453125) + params.guard.w;
    for (uint y = lo.y; y <= hi.y; ++y)
        for (uint x = lo.x; x <= hi.x; ++x)
            if (!(nearest < safeDepth(pyramid[offset + y * size.x + x]))) return false;
    return true;
}

[numthreads(64,1,1)]
void queryMain(uint3 id : SV_DispatchThreadID) {
    if (id.x >= params.control.x || id.y != 0u || id.z != 0u) return;
    rejected[id.x] = occluded(boxes[id.x]) ? 1u : 0u;
}
