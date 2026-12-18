// Bounded particle storage and optional stable far-to-near order.
// The first ten vectors may share the constants of a local gas solver.
struct ParticleParams {
    float4 grid, origin, control;
    float4 a0, b0, a1, b1, a2, b2;
    float4 options;
    float4 reserved[6];
    float4 view, setup, physics, stage;
};
struct Particle {
    float4 positionAge, velocityLife, priorSize, style;
};
[[vk::binding(0,0)]] ConstantBuffer<ParticleParams> config : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float4> motion : register(t1);
[[vk::binding(2,0)]] StructuredBuffer<float4> gas : register(t2);
[[vk::binding(3,0)]] RWStructuredBuffer<Particle> pool : register(u3);
[[vk::binding(4,0)]] RWStructuredBuffer<uint2> order : register(u4);
[[vk::binding(6,0)]] RWStructuredBuffer<uint> arguments : register(u6);

static const uint FLOW = 1u, WOOD = 2u, FLOOR = 4u, WIND = 8u;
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

// Sample the post-projection velocity and heat at the particle centre.
float4 flowNode(uint i) { return float4(motion[i].xyz, gas[i].y); }
float4 flowAt(float3 p, float3 ambient) {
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

void collide(inout float3 p, inout float3 v, float3 normal, float penetration, float bounce) {
    if (penetration <= 0.) return;
    p += penetration * normal;
    float speed = dot(v,normal);
    if (speed < 0.)
        v = .66 * (v - speed*normal) - (speed < -.33 ? bounce*speed : 0.) * normal;
}

void cylinderContact(inout float3 p, inout float3 v, float radius, float4 a, float4 b, float bounce) {
    float3 axis = b.xyz - a.xyz;
    float span = length(axis);
    if (span < .0001 || a.w <= 0.) return;
    axis /= span;
    float t = dot(p - a.xyz,axis);
    float3 radial = p - a.xyz - t*axis;
    float dist = length(radial);
    float side = a.w - dist;
    float end = min(t, span-t);
    if (side + radius <= 0. || end + radius <= 0.) return;
    float3 normal = dist > 1.e-6 ? radial / max(dist,1.e-6) : float3(0.,1.,0.);
    if (end < side) normal = t < .5*span ? -axis : axis;
    collide(p,v,normal,radius + min(side,end),bounce);
}

void contacts(inout float3 p, inout float3 v, float radius, float bounce) {
    if (enabled(WOOD)) {
        cylinderContact(p,v,radius,config.a0,config.b0,bounce);
        cylinderContact(p,v,radius,config.a1,config.b1,bounce);
        cylinderContact(p,v,radius,config.a2,config.b2,bounce);
    }
    if (enabled(FLOOR))
        collide(p,v,float3(0.,1.,0.),config.physics.y+radius-p.y,bounce);
}

Particle emitParticle(uint slot, uint seed) {
    float3 r = noise3(seed);
    float3 direction = noise3(seed ^ 0x82bd9cd3u);
    float unique = random01(seed,4u);
    float shape = random01(seed,5u);
    bool flake = slot < uint(config.setup.z);
    float3 p, v;
    float size, life, heat;
    if (enabled(WOOD)) {
        // A strip just above a log. The upper log can overhang the lower pair.
        uint source = mixBits(seed) % 3u;
        float4 a = source == 0u ? config.a0 : (source == 1u ? config.a1 : config.a2);
        float4 b = source == 0u ? config.b0 : (source == 1u ? config.b1 : config.b2);
        p = lerp(a.xyz,b.xyz,.5+.42*r.x) + a.w*float3(.24*r.y,1.13,.46*r.z);
        size = flake ? .0026+.0032*unique : .00068+.0009*unique;
        life = flake ? 1.35+shape*1.6 : .53+.79*shape;
        heat = flake ? .37+.38*unique : .88+.12*unique;
        v = float3(.43*direction.x, flake ? 1.1+.48*direction.y : 2.65+1.23*direction.y, .43*direction.z);
    } else {
        p = config.a0.xyz + r*config.b0.xyz;
        v = config.a1.xyz + direction*config.b1.xyz;
        size = config.a0.w;
        life = config.b0.w;
        heat = config.b1.w;
    }
    contacts(p,v,size,0.);
    Particle s;
    s.positionAge = float4(p,0.);
    s.velocityLife = float4(v,life);
    s.priorSize = float4(p,size);
    s.style = float4(heat,6.2831853*shape,flake ? 1. : 0.,unique);
    return s;
}

Particle integrate(Particle s, float dt) {
    float3 p = s.positionAge.xyz, v = s.velocityLife.xyz;
    float size = s.priorSize.w;
    s.priorSize.xyz = p;
    bool flake = s.style.z > .5;
    float spin = (s.style.w < .5 ? -1. : 1.) * (4.1 + 6.7*s.style.w);
    float3 air = 0.;
    if (enabled(WIND)) air = float3(config.control.z,0.,config.physics.z);
    float heat = 0.;
    if (enabled(FLOW)) {
        float4 flow = flowAt(p,air);
        air = lerp(air,flow.xyz,config.physics.w);
        heat = flow.w;
    }
    float drag = max(0.,config.a1.w);
    float3 acceleration = float3(0.,config.physics.x,0.);
    if (enabled(WOOD)) {
        drag = flake ? 13.+6.*s.style.w : 4.1+2.7*s.style.w;
        acceleration.y += min(1.,heat) * (flake ? 9. : 8.);
        if (flake) {
            acceleration.y *= .44;
            acceleration.xz += float2(sin(s.style.y),cos(1.7*s.style.y))*3.9;
        }
    }
    float decay = exp(-dt*drag);
    float impulse = drag*dt > .0001 ? (1.-decay) / max(drag,1.e-6) : dt*(1.-.5*dt*drag);
    v += ((air-v)*drag + acceleration)*impulse;
    // Two short segments reduce tunnelling through the smallest wood proxy.
    [unroll] for (int i=0; i<2; ++i) {
        p += (.5*dt)*v;
        contacts(p,v,size,flake ? .09 : .31);
    }
    s.style.x *= exp(-dt*(flake ? .73 : 1.55));
    s.style.y += spin * dt * saturate(4.*length(v));
    s.velocityLife.xyz = v;
    s.positionAge = float4(p,s.positionAge.w+dt);
    return s;
}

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
        if (config.control.x > .01667) s = pool[slot];
        if (s.positionAge.w >= 0.) {
            s = integrate(s,dt);
            if (s.positionAge.w >= s.velocityLife.w) s.positionAge.w = -1.;
        } else if (config.control.y > 0.) {
            uint tick = uint(round(config.control.x / dt));
            uint seed = mixBits(slot ^ mixBits(uint(config.control.w)) ^ (tick * 0x7feb352du));
            float start = enabled(WOOD) ? smoothstep(.18,.69,config.control.x) : 1.;
            if (random01(seed,6u) < saturate(7.5*dt*config.control.y*start))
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
    arguments[0] = 6u;
    arguments[1] = low;
    arguments[2] = 0u;
    arguments[3] = 0u;
}
