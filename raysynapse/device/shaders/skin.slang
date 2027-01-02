// Linear blend skinning of a caller-supplied rest stream with up to eight
// influences per vertex. Matches raysynapse::animation::Player::skin: blended
// affine rows, cofactor normals (correct for nonuniform scale), tangent
// Gram-Schmidt against the new normal and handedness flip on reflection.
struct SkinProfile {
    uint count;
    uint joints; // current rows at [0, joints), prior rows at [joints, 2*joints)
    uint motion; // 1 writes previous position and packed RGB8 into COLOR. 2 more: the last submitted stream survives in posed.
    uint first;  // where this dispatch starts
    uint restFirst, weightFirst, paletteShift, reserved;
};
struct Vertex64 {
    float4 positionNormalX;
    float4 normalYZUv;
    float4 tangent;
    float4 color;
};
struct Influence {
#ifdef FOUR_WEIGHTS
    uint4 joints0;
    float4 weights0;
#elif defined(PAIRED_JOINTS)
    uint4 pairs; // Even slot in the low 16 bits, odd slot in the high 16.
    float4 weights0, weights1;
#else
    uint4 joints0, joints1;
    float4 weights0, weights1;
#endif
};
// (column0.xyz, t.x), (column1.xyz, t.y), (column2.xyz, t.z)
struct Joint {
    float4 x, y, z;
};
[[vk::binding(0,0)]] ConstantBuffer<SkinProfile> skin : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<Vertex64> restPose : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<Influence> influences : register(t1);
[[vk::binding(3,0)]] StructuredBuffer<Joint> palette : register(t2);
[[vk::binding(4,0)]] RWStructuredBuffer<Vertex64> posed : register(u0);

void accumulate(inout Joint m, uint joint, float w, uint base) {
    if (w == 0.)
        return;
    Joint p = palette[base + joint];
    m.x += p.x * w;
    m.y += p.y * w;
    m.z += p.z * w;
}

// Slot order from zero, as the CPU path accumulates active influences.
Joint blend(Influence f, uint base) {
    // Stored joint indices name the first owner. Shift both poses in full
    // precision, independently of the packed 16-bit indices.
    base += skin.paletteShift;
    Joint m;
    m.x = float4(0.);
    m.y = float4(0.);
    m.z = float4(0.);
#ifdef PAIRED_JOINTS
    // Decode before adding the prior pose's base, which can exceed 16 bits.
    accumulate(m, f.pairs.x & 0xffffu, f.weights0.x, base);
    accumulate(m, f.pairs.x >> 16u, f.weights0.y, base);
    accumulate(m, f.pairs.y & 0xffffu, f.weights0.z, base);
    accumulate(m, f.pairs.y >> 16u, f.weights0.w, base);
    accumulate(m, f.pairs.z & 0xffffu, f.weights1.x, base);
    accumulate(m, f.pairs.z >> 16u, f.weights1.y, base);
    accumulate(m, f.pairs.w & 0xffffu, f.weights1.z, base);
    accumulate(m, f.pairs.w >> 16u, f.weights1.w, base);
#else
    accumulate(m, f.joints0.x, f.weights0.x, base);
    accumulate(m, f.joints0.y, f.weights0.y, base);
    accumulate(m, f.joints0.z, f.weights0.z, base);
    accumulate(m, f.joints0.w, f.weights0.w, base);
#ifndef FOUR_WEIGHTS
    accumulate(m, f.joints1.x, f.weights1.x, base);
    accumulate(m, f.joints1.y, f.weights1.y, base);
    accumulate(m, f.joints1.z, f.weights1.z, base);
    accumulate(m, f.joints1.w, f.weights1.w, base);
#endif
#endif
    return m;
}

float3 transformPoint(Joint m, float3 p) {
    return m.x.xyz * p.x + m.y.xyz * p.y + m.z.xyz * p.z + float3(m.x.w, m.y.w, m.z.w);
}

float3 unitOr(float3 v, float3 fallback) {
    float square = dot(v, v);
    return square > 1e-18 ? v * rsqrt(square) : fallback;
}

[numthreads(128,1,1)]
void skinVertices(uint3 thread : SV_DispatchThreadID) {
    if (thread.x >= skin.count)
        return;
    uint i = skin.first + thread.x;
    Vertex64 v = restPose[skin.restFirst + thread.x];
    Influence f = influences[skin.weightFirst + thread.x];
    Joint m = blend(f, 0);
    float3 c0 = m.x.xyz, c1 = m.y.xyz, c2 = m.z.xyz;
    float3 p = v.positionNormalX.xyz;
    float3 point = transformPoint(m, p);
    float3 k0 = cross(c1, c2), k1 = cross(c2, c0), k2 = cross(c0, c1);
    float flip = dot(c0, k0) < 0. ? -1. : 1.;
    float3 n0 = float3(v.positionNormalX.w, v.normalYZUv.xy);
    float3 n = unitOr((k0 * n0.x + k1 * n0.y + k2 * n0.z) * flip, n0);
    float3 t0 = v.tangent.xyz;
    float3 t = c0 * t0.x + c1 * t0.y + c2 * t0.z;
    t = unitOr(t - dot(n, t) * n, t0);
    if (skin.motion != 0u) {
#ifdef RETAIN_POSED
        // Each thread owns one output and reads its old value before writing.
        // This includes morph displacement absent from the current rest stream.
        float3 last;
        [branch] if ((skin.motion & 2u) != 0u)
            last = posed[i].positionNormalX.xyz;
        else
            last = transformPoint(blend(f, skin.joints), p);
#else
        float3 last = transformPoint(blend(f, skin.joints), p);
#endif
        uint3 rgb = uint3(saturate(v.color.xyz) * 255. + .5);
        v.color = float4(last, float(rgb.x | (rgb.y << 8) | (rgb.z << 16)));
    }
    v.positionNormalX = float4(point, n.x);
    v.normalYZUv.xy = n.yz;
    v.tangent = float4(t, v.tangent.w * flip);
    posed[i] = v;
}
