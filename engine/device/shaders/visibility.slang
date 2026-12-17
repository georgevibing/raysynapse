// Host layout and limits: ../visibility.hpp. Camera rays use scaled half-frustum basis
// vectors and a unit forward, all in the same local coordinates as the anchors.
struct Camera {
    float4 vp[4];
    float4 eyeTime, right, up, forward, size;
};
struct Root {
    float4 a, b;
};
struct Prototype {
    uint4 range;
    float4 sphere, cutoffs, tuning, options, transition;
};
[[vk::binding(0,0)]] ConstantBuffer<Camera> camera : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<Root> roots : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<uint4> blocks : register(t1);
[[vk::binding(3,0)]] StructuredBuffer<Prototype> prototypes : register(t2);
[[vk::binding(4,0)]] StructuredBuffer<uint4> meshes : register(t3);
[[vk::binding(5,0)]] RWStructuredBuffer<uint> scratch : register(u0);
[[vk::binding(6,0)]] RWStructuredBuffer<uint> commands : register(u1);
[[vk::binding(7,0)]] RWStructuredBuffer<Root> records : register(u2);

static const uint THREADS = 128u;
static const uint STRIDE = 136u;
static const uint HIDDEN = 6u;
groupshared uint2 running[128];

// All lanes participate, including padding. Read and write in disjoint phases.
uint2 scan(uint lane, uint2 x) {
    running[lane] = x;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride = 1u; stride < THREADS; stride <<= 1u) {
        if (lane >= stride) x += running[lane - stride];
        GroupMemoryBarrierWithGroupSync();
        running[lane] = x;
        GroupMemoryBarrierWithGroupSync();
    }
    return x;
}

// Each side plane has a normal of length s * sqrt(1+s*s) for a scaled
// camera axis of length s. Keep near, grazing, and numerically uncertain roots.
bool outside(float3 delta, float depth, float radius, float3 axis) {
    float s2 = dot(axis,axis);
    return abs(dot(delta,axis)) > depth * s2 + radius * sqrt(s2 * (1. + s2));
}
// With right.w = 1 the host supplies an orthographic light transform in
// column-major order. Test each sphere against the light's actual volume, not
// the eye frustum. Keep the eye/focal terms for the same LOD in both passes.
bool outsideLight(float3 centre, float radius) {
    float3 c0 = camera.vp[0].xyz, c1 = camera.vp[1].xyz, c2 = camera.vp[2].xyz;
    float3 q = c0 * centre.x + c1 * centre.y + c2 * centre.z + camera.vp[3].xyz;
    float3 r = radius * sqrt(c0*c0 + c1*c1 + c2*c2);
    return abs(q.x) > 1. + r.x || abs(q.y) > 1. + r.y || q.z < -r.z || q.z > 1. + r.z;
}
// Clip the centre line of the swept sphere against each eye plane expanded
// by the caster radius plus a world-space filter and bias guard. This tests
// possible receivers, including those lit by off-camera objects. Only enabled
// for directional shadows that are sampled by this one perspective view.
void clipSweep(float3 plane, float3 delta, float3 axis, float radius, inout float2 interval) {
    float a=dot(plane,delta)+length(plane)*radius;
    float b=dot(plane,axis);
    // A nearly parallel trajectory is unconstrained on this plane. It may
    // retain some extra geometry but cannot eliminate a possible caster.
    if(b>1.e-6) interval.x=max(interval.x,-a/b);
    if(b< -1.e-6) interval.y=min(interval.y,-a/b);
}
bool missesReceivers(float3 delta,float radius) {
    float3 depth=float3(camera.vp[0].z,camera.vp[1].z,camera.vp[2].z);
    float norm=length(depth);
    if(norm<1.e-10)return false;
    float3 axis=depth/norm;
    float2 interval=float2(0.,1.01/norm+radius);
    float3 right=camera.right.xyz, up=camera.up.xyz, front=camera.forward.xyz;
    float3 h=front*dot(right,right), v=front*dot(up,up);
    clipSweep(h+right,delta,axis,radius,interval);
    clipSweep(h-right,delta,axis,radius,interval);
    clipSweep(v+up,delta,axis,radius,interval);
    clipSweep(v-up,delta,axis,radius,interval);
    return interval.x>interval.y;
}
uint classify(Root item, Prototype p, out uint fade) {
    fade=0u;
    bool companion=p.transition.w>.5;
    if (companion && camera.right.w>.5) return HIDDEN;
    float3 delta = item.a.xyz - camera.eyeTime.xyz;
    delta.y += item.a.w * p.sphere.x;
    float scaleXZ = length(item.b.xy);
    float3 extents = float3(p.sphere.y, p.sphere.w * abs(item.b.z) * scaleXZ,0.);
    float radius = p.options.x + abs(item.a.w)*length(extents.xy) + p.sphere.z*scaleXZ;
    if (radius > 0.) {
        radius += .005 + length(delta) * 1.e-5;
        if (camera.right.w > .5) {
            if (outsideLight(delta + camera.eyeTime.xyz, radius)) return HIDDEN;
            if(camera.forward.w>0. && missesReceivers(delta,radius+camera.forward.w))return HIDDEN;
        } else {
            float z = dot(delta,camera.forward.xyz);
            if (z < -radius || outside(delta,z,radius,camera.right.xyz) ||
                outside(delta,z,radius,camera.up.xyz)) return HIDDEN;
        }
    }
    if (p.range.w == 1u && p.tuning.z <= p.tuning.y) return 0u;
    // Keep stochastic density choices independent of dispatch order and camera motion.
    uint seed = asuint(item.b.x) ^ (asuint(item.b.y) * 0x9e3779b1u);
    seed = (seed ^ (seed >> 16u)) * 0x7feb352du;
    seed = (seed ^ (seed >> 15u)) * 0x846ca68bu;
    float r = float((seed ^ (seed >> 16u)) >> 8u) / 16777216.;
    float d = length(delta);
    if (p.tuning.z > p.tuning.y && r < smoothstep(p.tuning.y,p.tuning.z,d))
        return HIDDEN;
    if (p.range.w == 1u) return 0u;
    // A shadow may use a minimum object-space sample pitch. Leave up.w
    // zero to follow the eye exactly at contacts and on ordinary cameras.
    float pitch = camera.right.w > .5 ? max(0.,camera.up.w) : 0.;
    float lod = max(pitch,d * (2. * length(camera.up.xyz) / camera.size.y)) *
                (1. + (2. * r - 1.) * p.tuning.w) * p.options.y;
    // At very high resolution the projected size could request a finer mesh
    // than a stream can provide at its boundary. Walk through intermediate
    // levels first. Jitter inside the transition only, never beyond its end.
    if (p.options.w > p.options.z && d > p.options.z) {
        float blend = saturate((d - p.options.z) / (p.options.w - p.options.z));
        blend += (r - .5) * blend * (1.-blend);
        float finalCut = p.range.w == 6u ? p.tuning.x : p.cutoffs[min(3u,p.range.w - 2u)];
        lod = max(lod, finalCut * blend * (1. + p.transition.z));
    }
    if (p.transition.z>0. && camera.right.w<=.5) {
        [unroll] for (uint j=0u; j<5u; ++j) {
            float cut=j==4u?p.tuning.x:p.cutoffs[min(3u,j)];
            float halfBand=cut*p.transition.z;
            if (j+1u<p.range.w && abs(lod-cut)<halfBand) {
                uint coarse=uint(round(255.*smoothstep(cut-halfBand,cut+halfBand,lod)));
                fade=512u | (companion ? 256u+coarse : 255u-coarse);
                return companion ? j+1u : j;
            }
        }
        if(companion)return HIDDEN;
    }
    uint level = 0u;
    [unroll] for (uint i = 0u; i < 4u; ++i)
        level += uint(i+1u < p.range.w && lod >= p.cutoffs[i]);
    level += uint(p.range.w == 6u && lod >= p.tuning.x);
    return min(level,p.range.w-1u);
}
uint extractCount(uint2 packed, uint level) {
    return (packed[level >> 2u] >> ((level & 3u) * 8u)) & 255u;
}

// Classify each anchor only once. Six packed byte counters cannot carry since
// this local scan contains at most 128 entries per bin. Preserve submission order.
[numthreads(128,1,1)]
void classifyMain(uint3 id : SV_GroupID, uint lane : SV_GroupIndex) {
    uint4 b = blocks[id.x];
    uint level = HIDDEN, fade = 0u;
    // Nonzero references point into the mask tail of the block buffer.
    // Suppressed lanes participate in the scan with zero contribution.
    bool masked = false;
    if (b.w != 0u) {
        uint4 hide = blocks[b.w];
        masked = (hide[lane >> 5u] & (1u << (lane & 31u))) != 0u;
    }
    if (lane < b.y && !masked) level = classify(roots[b.x + lane],prototypes[b.z],fade);
    uint2 flag = uint2(0u);
    if (level != HIDDEN) flag[level >> 2u] = 1u << ((level & 3u) * 8u);
    uint2 sums = scan(lane,flag);
    uint base = id.x * STRIDE;
    if (lane == THREADS - 1u) {
        scratch[base] = sums.x;
        scratch[base+1u] = sums.y;
    }
    uint rank = extractCount(sums,level);
    scratch[base + 8u + lane] = (fade << 16u) | (level * 256u + rank);
}

uint2 population(uint block, uint level) {
    uint2 totals = uint2(scratch[block*STRIDE],scratch[block*STRIDE+1u]);
    uint earlier = 0u;
    [unroll] for (uint i = 0u; i < 5u; ++i)
        if (i < level) earlier += extractCount(totals,i);
    return uint2(extractCount(totals,level),earlier);
}

// One group per command, even when a prototype has zero resident blocks.
// Prefix the level's population and all earlier tiers to share the same reservation.
[numthreads(128,1,1)]
void prefixMain(uint3 id : SV_GroupID, uint lane : SV_GroupIndex) {
    uint4 mesh = meshes[id.x];
    uint4 r = prototypes[mesh.w].range;
    uint level = id.x - r.z;
    uint begin = r.x + r.y * lane / THREADS;
    uint end = r.x + r.y * (lane+1u) / THREADS;
    uint2 n = uint2(0u);
    for (uint i = begin; i < end; ++i) n += population(i,level);
    uint2 subtotal = scan(lane,n);
    uint2 total = running[THREADS-1u];
    uint first = r.x * THREADS + total.y;
    uint offset = first + subtotal.x - n.x;
    for (uint i = begin; i < end; ++i) {
        scratch[i * STRIDE + 2u + level] = offset;
        offset += population(i,level).x;
    }
    if (lane == 0u) {
        uint at = id.x * 5u;
        commands[at] = mesh.x;
        commands[at+1u] = total.x;
        commands[at+2u] = mesh.y;
        commands[at+3u] = mesh.z;
        commands[at+4u] = first;
    }
}

[numthreads(128,1,1)]
void scatterMain(uint3 id : SV_GroupID, uint lane : SV_GroupIndex) {
    uint base = id.x * STRIDE;
    uint tag = scratch[base+8u+lane];
    uint level = (tag >> 8u) & 255u;
    if (level != HIDDEN) {
        uint dst = scratch[base+2u+level] + (tag & 255u) - 1u;
        Root output=roots[blocks[id.x].x+lane];
        // During fades reserve the sign and nine low mantissa bits of
        // a positive scalar. Keep roots and the regular path byte exact.
        uint blend=tag >> 16u;
        if(blend!=0u)
            output.b.w=asfloat((asuint(output.b.w) & 0x7ffffe00u) | 0x80000000u | (blend&511u));
        records[dst]=output;
    }
}
