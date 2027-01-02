// The brazier owns its emission pattern, fuel contacts and airborne motion.
#define PARTICLE_CUSTOM 1
#define PARTICLE_CUSTOM_FLOW 1
#include "raysynapse/device/shaders/particles.slang"

[[vk::binding(2,0)]] StructuredBuffer<float4> gas : register(t2);
static const uint WOOD = 2u;
float4 flowNode(uint i) { return float4(motion[i].xyz, gas[i].y); }

float spawnProbability(float dt) {
    float start = enabled(WOOD) ? smoothstep(.18,.69,config.control.x) : 1.;
    return saturate(7.5*dt*config.control.y*start);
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
        cylinderContact(p,v,radius,config.source[0],config.source[1],bounce);
        cylinderContact(p,v,radius,config.source[2],config.source[3],bounce);
        cylinderContact(p,v,radius,config.source[4],config.source[5],bounce);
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
        float4 a = source == 0u ? config.source[0] : (source == 1u ? config.source[2] : config.source[4]);
        float4 b = source == 0u ? config.source[1] : (source == 1u ? config.source[3] : config.source[5]);
        p = lerp(a.xyz,b.xyz,.5+.42*r.x) + a.w*float3(.24*r.y,1.13,.46*r.z);
        size = flake ? .0026+.0032*unique : .00068+.0009*unique;
        life = flake ? 1.35+shape*1.6 : .53+.79*shape;
        heat = flake ? .37+.38*unique : .88+.12*unique;
        v = float3(.43*direction.x, flake ? 1.1+.48*direction.y : 2.65+1.23*direction.y, .43*direction.z);
    } else {
        p = config.source[0].xyz + r*config.source[1].xyz;
        v = config.source[2].xyz + direction*config.source[3].xyz;
        size = config.source[0].w;
        life = config.source[1].w;
        heat = config.source[3].w;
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
    float drag = max(0.,config.source[2].w);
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
