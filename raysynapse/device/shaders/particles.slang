// Bounded particle storage and optional stable far-to-near order.
// To supply a custom simulation, define PARTICLE_CUSTOM, include this file,
// then implement spawnProbability, emitParticle and integrate as below.
#if defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN) && !defined(PARTICLE_CUSTOM) && !defined(PARTICLE_CUSTOM_FLOW)
// Mesa 22.2.5 llvmpipe can lose the rate and seed when loading this
// float4 across divergent branches. Read each scalar at the same offset.
struct ParticleControl {
    float x, y, z, w;
};
#else
typealias ParticleControl = float4;
#endif
struct ParticleParams {
    float4 grid, origin;
    ParticleControl control;
    float4 source[6];
    float4 options;
    float4 reserved[6];
    float4 view, setup, physics, stage;
};
struct Particle {
    float4 positionAge, velocityLife, priorSize, style;
};
[[vk::binding(0,0)]] ConstantBuffer<ParticleParams> config : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float4> motion : register(t1);
[[vk::binding(3,0)]] RWStructuredBuffer<Particle> pool : register(u3);
[[vk::binding(4,0)]] RWStructuredBuffer<uint2> order : register(u4);
[[vk::binding(6,0)]] RWStructuredBuffer<uint> arguments : register(u6);

static const uint FLOW = 1u, FLOOR = 4u, WIND = 8u;
static const uint EMPTY = 0xffffffffu;
static const uint BLOCK = 128u;
uint capacity() { return min(uint(config.setup.x),65536u); }
bool enabled(uint flag) { return (uint(config.setup.w) & flag) != 0u; }

// Each slot has a private sequence. Draw order never feeds the seed.
uint mixBits(uint h) {
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    return h ^ (h >> 16u);
}
float random01(uint seed, uint lane) {
    return float(mixBits(seed + 0x9e3779b9u * lane) >> 8u) / 16777216.;
}
float3 noise3(uint seed) {
    return 2. * float3(random01(seed,1u), random01(seed,2u), random01(seed,3u)) - 1.;
}

// Cell-centred trilinear sampling. A host may supply an additional attribute
// in the fourth component, e.g. for custom drag or collision response.
#ifndef PARTICLE_CUSTOM_FLOW
float4 flowNode(uint i) { return motion[i]; }
#endif
float4 flowAt(float3 p, float3 ambient) {
    if (config.grid.w <= 0. || any(config.grid.xyz < 2.)) return float4(ambient,0.);
    uint3 n = uint3(config.grid.xyz);
    float3 q = (p - config.origin.xyz) / config.grid.w - .5;
    if (any(q < 0.) || any(q > config.grid.xyz - 1.)) return float4(ambient,0.);
    uint3 cell = min(uint3(q), n - 2u);
    float3 f = q - float3(cell);
    uint a = cell.x + n.x*(cell.y + n.y*cell.z);
    uint b = a+n.x, c = a+n.x*n.y, d = c+n.x;
    return lerp(lerp(lerp(flowNode(a),flowNode(a+1),f.x),lerp(flowNode(b),flowNode(b+1),f.x),f.y),
                lerp(lerp(flowNode(c),flowNode(c+1),f.x),lerp(flowNode(d),flowNode(d+1),f.x),f.y),f.z);
}

#ifndef PARTICLE_CUSTOM
// Independent slot emission. Zero rate drains existing particles.
float spawnProbability(float dt) {
    return saturate(dt * config.control.y);
}

Particle emitParticle(uint slot, uint seed) {
    float4 centreRadius = config.source[0], spreadLifetime = config.source[1];
    float3 p = centreRadius.xyz + noise3(seed)*spreadLifetime.xyz;
    float3 v = config.source[2].xyz + noise3(seed ^ 0x82bd9cd3u)*config.source[3].xyz;
    if (enabled(FLOOR)) p.y = max(p.y,config.physics.y+centreRadius.w);
    Particle s;
    s.positionAge = float4(p,0.);
    s.velocityLife = float4(v,spreadLifetime.w);
    s.priorSize = float4(p,centreRadius.w);
    s.style = config.source[4];
    return s;
}

Particle integrate(Particle s, float dt) {
    float3 p = s.positionAge.xyz, v = s.velocityLife.xyz;
    s.priorSize.xyz = p;
    float3 air = 0.;
    if (enabled(WIND)) air = float3(config.control.z,config.options.z,config.physics.z);
    if (enabled(FLOW)) air = lerp(air,flowAt(p,air).xyz,saturate(config.physics.w));
    float3 acceleration = float3(config.options.x,config.physics.x,config.options.y);
    float drag = max(0.,config.source[2].w);
    float decay = exp(-dt*drag);
    float impulse = drag*dt > .0001 ? (1.-decay) / max(drag,1.e-6) : dt*(1.-.5*dt*drag);
    v += ((air-v)*drag + acceleration)*impulse;
    p += dt*v;
    if (enabled(FLOOR) && p.y < config.physics.y + s.priorSize.w) {
        p.y = config.physics.y + s.priorSize.w;
        if (v.y < 0.) v.y = -v.y * saturate(config.options.w);
    }
    s.velocityLife.xyz = v;
    s.positionAge = float4(p,s.positionAge.w+dt);
    return s;
}
#endif

uint2 depthKey(uint slot, Particle s) {
    float depth = dot(s.positionAge.xyz,config.view.xyz) - config.view.w;
    uint key = EMPTY;
    if (s.positionAge.w >= 0. && depth > config.stage.y && (config.stage.z <= 0. || depth <= config.stage.z))
        key = ~asuint(depth);
    return uint2(key,slot);
}

[numthreads(128,1,1)]
void particleStep(uint3 id : SV_DispatchThreadID) {
    uint slot = id.x;
    if (slot >= capacity()) return;
    float dt = config.origin.w;
    Particle s = (Particle)0;
    s.positionAge.w = -1.;
    if (slot < uint(config.setup.y)) {
        if (config.control.x > dt) s = pool[slot];
        if (s.positionAge.w >= 0.) {
            s = integrate(s,dt);
            if (s.positionAge.w >= s.velocityLife.w) s.positionAge.w = -1.;
        } else if (config.control.y > 0.) {
            uint tick = uint(round(config.control.x / dt));
            uint seed = mixBits(slot ^ mixBits(uint(config.control.w)) ^ (tick * 0x7feb352du));
            if (random01(seed,6u) < spawnProbability(dt))
                s = emitParticle(slot,seed);
        }
    }
    pool[slot] = s;
    order[slot] = depthKey(slot,s);
}

// Additional cameras and paused frames can reorder without a simulation step.
[numthreads(128,1,1)]
void particleKeys(uint3 id : SV_DispatchThreadID) {
    if (id.x < capacity()) order[id.x] = depthKey(id.x,pool[id.x]);
}

// Stable least-significant-digit radix order. One invocation owns one
// contiguous block. No atomics, lane scheduling or wave size assumptions.
uint sourceBase() { return (uint(config.stage.x) & 1u) * capacity(); }
uint digit(uint key) { return (key >> (4u * uint(config.stage.x))) & 15u; }
uint tableBase(uint block) { return 2u * capacity() + 16u * block; }

[numthreads(1,1,1)]
void particleHistogram(uint3 id : SV_DispatchThreadID) {
    uint first = id.x * BLOCK;
    if (first >= capacity()) return;
    uint counts[16];
    [unroll] for (uint j=0; j<16; ++j) counts[j] = 0u;
    [loop] for (uint i=first; i<min(first+BLOCK,capacity()); ++i)
        ++counts[digit(order[sourceBase()+i].x)];
    [unroll] for (uint j=0; j<16; ++j)
        order[tableBase(id.x)+j] = uint2(counts[j],0u);
}

[numthreads(1,1,1)]
void particlePrefix(uint3 id : SV_DispatchThreadID) {
    uint blocks = (capacity()+BLOCK-1u) / BLOCK;
    uint offset = 0u;
    [loop] for (uint j=0; j<16; ++j) {
        [loop] for (uint b=0; b<blocks; ++b) {
            uint i = tableBase(b)+j;
            uint count = order[i].x;
            order[i] = uint2(count,offset);
            offset += count;
        }
    }
}

[numthreads(1,1,1)]
void particleScatter(uint3 id : SV_DispatchThreadID) {
    uint first = id.x * BLOCK;
    if (first >= capacity()) return;
    uint offsets[16];
    [unroll] for (uint j=0; j<16; ++j) offsets[j] = order[tableBase(id.x)+j].y;
    [loop] for (uint i=first; i<min(first+BLOCK,capacity()); ++i) {
        uint2 item = order[sourceBase()+i];
        uint rank = offsets[digit(item.x)]++;
        order[capacity()-sourceBase()+rank] = item;
    }
}

[numthreads(1,1,1)]
void particleIndirect(uint3 id : SV_DispatchThreadID) {
    uint low=0u, high=capacity();
    [loop] while (low < high) {
        uint mid = (low+high)/2u;
        if (order[mid].x == EMPTY) high=mid; else low=mid+1u;
    }
    // A caller can use a custom shape in place of a two-triangle billboard.
    arguments[0] = config.stage.w > 0. ? uint(config.stage.w) : 6u;
    arguments[1] = low;
    arguments[2] = 0u;
    arguments[3] = 0u;
}
