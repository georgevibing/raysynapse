// Include with FLOW_CUSTOM to supply FlowParams, inletVelocity(),
// expansionRate(), pressureRetention(), speedLimit() and advectMain.
// The default path transports four passive channels without injecting any
// sources. Velocity holds positive-face fluxes. W below -1.5 marks a solid.
#ifndef FLOW_CUSTOM
struct FlowParams {
    float4 grid, origin, boundary, options;
};
float3 inletVelocity(FlowParams p) { return p.boundary.xyz; }
float expansionRate(FlowParams p, float4 value) { return 0.; }
float pressureRetention(FlowParams p) { return p.options.x; }
float speedLimit(FlowParams p) { return p.boundary.w; }
#endif

[[vk::binding(0,0)]] ConstantBuffer<FlowParams> domain : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float4> velocityIn : register(t1);
[[vk::binding(2,0)]] StructuredBuffer<float4> fieldIn : register(t2);
[[vk::binding(3,0)]] RWStructuredBuffer<float4> velocityOut : register(u3);
[[vk::binding(4,0)]] RWStructuredBuffer<float4> fieldOut : register(u4);
[[vk::binding(5,0)]] StructuredBuffer<float2> pressureIn : register(t5);
[[vk::binding(6,0)]] RWStructuredBuffer<float2> pressureOut : register(u6);

uint indexOf(uint3 c) {
    uint3 n = uint3(domain.grid.xyz);
    return c.x + n.x * (c.y + n.y * c.z);
}
// Trilinear departure sample. For a quadratic field, subtract the exact
// linear interpolation error in each axis, then enforce donor extrema.
float4 transport(StructuredBuffer<float4> data, float3 back, bool correct) {
    float3 q = clamp(back, 0., domain.grid.xyz - 1.);
    uint3 c = min(uint3(q), uint3(domain.grid.xyz) - 2u);
    float3 w = q - float3(c);
    uint dy = uint(domain.grid.x), dz = dy * uint(domain.grid.y);
    uint a = indexOf(c), b = a + dy, d = a + dz, e = d + dy;
    float4 a0 = data[a], a1 = data[a+1], b0 = data[b], b1 = data[b+1];
    float4 d0 = data[d], d1 = data[d+1], e0 = data[e], e1 = data[e+1];
    float4 value = lerp(lerp(lerp(a0,a1,w.x), lerp(b0,b1,w.x), w.y),
                        lerp(lerp(d0,d1,w.x), lerp(e0,e1,w.x), w.y), w.z);
    if (correct) {
        uint3 m = clamp(uint3(q + .5), 1u, uint3(domain.grid.xyz) - 2u);
        uint i = indexOf(m);
        float4 linear = value;
        float4 twice = 2. * data[i];
        float3 error = .5 * w * (1. - w);
        value -= error.x * (data[i-1] + data[i+1] - twice)
               + error.y * (data[i-dy] + data[i+dy] - twice)
               + error.z * (data[i-dz] + data[i+dz] - twice);
        float4 low = min(min(min(a0,a1),min(b0,b1)),min(min(d0,d1),min(e0,e1)));
        float4 high = max(max(max(a0,a1),max(b0,b1)),max(max(d0,d1),max(e0,e1)));
        // Limit the correction near discontinuities. Full correction at
        // a sparse moving front can flatten it against the donor maximum.
        float4 weight = 1. - .42*smoothstep(.11,.46,high-low);
        value = lerp(linear,clamp(value,low,high),weight);
    }
    return value;
}

#ifndef FLOW_CUSTOM
[numthreads(8,4,4)]
void advectMain(uint3 c : SV_DispatchThreadID) {
    if (any(c >= uint3(domain.grid.xyz))) return;
    uint i = indexOf(c);
    float3 back = float3(c) - velocityIn[i].xyz * (domain.origin.w / domain.grid.w);
    velocityOut[i] = transport(velocityIn, back, false);
    fieldOut[i] = transport(fieldIn, back, domain.options.y != 0.);
}
#endif

// Positive-face fluxes share one owner. Backward difference of these
// fluxes composed with a forward gradient gives a six-point Laplacian.
// The temporary velocity marker -2 never appears in the projected field.
static const float SOLID = -1000.;
[numthreads(8,4,4)]
void divergenceMain(uint3 c : SV_DispatchThreadID) {
    uint3 n = uint3(domain.grid.xyz);
    if (any(c >= n)) return;
    uint i = indexOf(c), dy = n.x, dz = n.x*n.y;
    float4 v = velocityIn[i];
    if (v.w < -1.5) {
        pressureOut[i] = float2(0., SOLID);
        return;
    }
    float3 flux = v.xyz;
    if (c.x + 1u < n.x && velocityIn[i+1].w < -1.5) flux.x = 0.;
    if (c.y + 1u < n.y && velocityIn[i+dy].w < -1.5) flux.y = 0.;
    if (c.z + 1u < n.z && velocityIn[i+dz].w < -1.5) flux.z = 0.;
    float3 incoming = inletVelocity(domain);
    if (c.x > 0u) incoming.x = velocityIn[i-1].x;
    if (c.y > 0u) incoming.y = velocityIn[i-dy].y;
    if (c.z > 0u) incoming.z = velocityIn[i-dz].z;
    // Pressure is scaled by dt / (density * cell size). A custom
    // divergence source may change the volume of a cell.
    float expansion = expansionRate(domain, fieldIn[i]);
    float retain = pressureRetention(domain);
    float initial = 0.;
    if (retain > 0.) initial = retain * pressureIn[i].x;
    pressureOut[i] = float2(initial, dot(flux - incoming, float3(1.)) - expansion);
}

float neighbor(uint i, float centre) {
    float2 p = pressureIn[i];
    return p.y == SOLID ? centre : p.x;
}
[numthreads(8,4,4)]
void pressureMain(uint3 c : SV_DispatchThreadID) {
    uint3 n = uint3(domain.grid.xyz);
    if (any(c >= n)) return;
    uint i = indexOf(c), dy = n.x, dz = n.x*n.y;
    float2 p = pressureIn[i];
    if (p.y != SOLID) {
        // Mirror across closed faces. Exterior positive faces have zero
        // pressure. Negative faces have prescribed inflow.
        float s = p.x;
        if (c.x > 0u) s = neighbor(i-1, p.x);
        if (c.y > 0u) s += neighbor(i-dy, p.x); else s += p.x;
        if (c.z > 0u) s += neighbor(i-dz, p.x); else s += p.x;
        if (c.x + 1u < n.x) s += neighbor(i+1, p.x);
        if (c.y + 1u < n.y) s += neighbor(i+dy, p.x);
        if (c.z + 1u < n.z) s += neighbor(i+dz, p.x);
        p.x = (s - p.y) / 6.;
    }
    pressureOut[i] = p;
}

float projectFace(uint j, float v, float p) {
    float2 next = pressureIn[j];
    return next.y == SOLID ? 0. : v + p - next.x;
}
[numthreads(8,4,4)]
void projectMain(uint3 c : SV_DispatchThreadID) {
    uint3 n = uint3(domain.grid.xyz);
    if (any(c >= n)) return;
    uint i = indexOf(c), dy = n.x, dz = n.x*n.y;
    float2 p = pressureIn[i];
    float4 v = velocityIn[i];
    if (p.y != SOLID) {
        if (c.x + 1u < n.x) v.x = projectFace(i+1,v.x,p.x); else v.x += p.x;
        if (c.y + 1u < n.y) v.y = projectFace(i+dy,v.y,p.x); else v.y += p.x;
        if (c.z + 1u < n.z) v.z = projectFace(i+dz,v.z,p.x); else v.z += p.x;
        float limit = speedLimit(domain);
        if (limit > 0.) v.xyz *= min(1., limit / max(.001,length(v.xyz)));
    } else {
        v = 0.;
    }
    velocityOut[i] = v;
    fieldOut[i] = fieldIn[i];
}
