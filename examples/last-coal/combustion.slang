#include "billet.slang"

// The three fuel proxies, combustion model and plume styling belong to
// this example. The reusable grid solver only knows about scalar fields.
struct PyroParams {
    float4 grid;    // cell counts, spacing (m)
    float4 origin;  // lower corner (m), time step (s)
    float4 control; // time (s), fuel, crosswind (m/s), integer seed
    float4 logA0, logB0, logA1, logB1, logA2, logB2;
    float4 options; // mode bits 1 quadratic, 2 warm pressure, 4 rolling plume
#ifdef PYRO_CUSTOM_DOMAIN
    float4 host[6];
#endif
};
#define FLOW_CUSTOM 1
typedef PyroParams FlowParams;
float3 inletVelocity(FlowParams p) { return float3(p.control.z,0.,0.); }
float expansionRate(FlowParams p, float4 f) {
    return p.grid.w * 5.2 * f.x * smoothstep(.14,.72,f.y);
}
float pressureRetention(FlowParams p) {
    return p.control.x > .01667 && (uint(p.options.x) & 2u) != 0u ? .35 : 0.;
}
float speedLimit(FlowParams p) { return 4.; }

#include "raysynapse/device/shaders/flow.slang"

// Signed distance with flat ends. The radius is constant on one segment.
float cylinder(float3 p, float4 a, float4 b) {
    float3 axis = b.xyz - a.xyz;
    float span = max(length(axis), 1.e-6);
    float3 radial = p - a.xyz;
    float t = dot(radial, axis) / span;
    float2 d = float2(length(radial - axis * (t / span)) - a.w, max(-t, t - span));
    return min(0., max(d.x, d.y)) + length(max(d, 0.));
}

float seedPhase() {
    uint h = uint(domain.control.w) + 0x9e3779b9u;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    return float(h >> 8u) * (6.283185307 / 16777216.);
}

// Curl modes of a vector potential. Each wave is transverse to its wave
// vector. Thermal weighting localises this stirring before projection.
float3 eddies(float3 p, float t, float phase, float tracer) {
    float a = sin(dot(p, float3(23.,17.,-11.)) - 13.1*t + phase);
    float b = sin(dot(p, float3(-13.,31.,21.)) - 24.7*t - 2.*phase);
    float c = sin(dot(p, float3(56.,-19.,38.)) + 15.3*t + 1.8*tracer);
    float d = sin(dot(p, float3(39.,63.,-68.)) - 52.*t + phase - 2.1*tracer);
    return float3(17.,-23.,0.) * (a / 28.6) + float3(0.,-21.,31.) * (b / 37.4)
         + float3(-19.,-56.,0.) * (c / 82.) + float3(68.,0.,39.) * (d / 135.);
}

// Larger, slower rolls carry cooler smoke across several small flame
// roots. The two vertical sheets curl about different horizontal axes.
// In the horizontal plane the final pair stirs the rising sheet sideways.
float3 rolls(float3 p, float t, float phase, float tracer) {
    float a = 12.3*p.x + 2.4*sin(4.5*p.z + 1.8*t + phase);
    float b = 13.7*p.y - 15.1*t + 1.2*sin(3.1*t + phase);
    float c = 16.9*p.z - 1.9*sin(6.6*p.x - 3.2*t);
    float d = 13.1*p.y - 18.7*t - .8*sin(2.6*t + phase);
    float swirl = sin(8.7*p.y - 9.2*t + 1.2*tracer);
    float3 rollX = float3(sin(a)*cos(b), -(.898*cos(a)*sin(b)), 0.);
    float3 rollZ = float3(0., -1.29*cos(c)*sin(d), sin(c)*cos(d));
    return rollX + .77*rollZ + .63*swirl*float3(sin(c),0.,-cos(a));
}

// A hot seam between the lower two sticks feeds the gaps. A thinner film
// feeds individual exposed wood surfaces. Phase varies along and across
// the grain so neighboring flame roots can split and rejoin independently.
void feed(float3 p, float skin, float t, float phase, float supply, inout float4 v, inout float4 f) {
    float3 centre = .25 * (domain.logA0.xyz + domain.logB0.xyz + domain.logA1.xyz + domain.logB1.xyz);
    float3 axis = domain.logB0.xyz - domain.logA0.xyz;
    float halfSpan = max(.5 * length(axis.xz), .001);
    float2 tangent = axis.xz / (2. * halfSpan);
    float3 delta = p - centre;
    float x = dot(delta.xz, tangent);
    float z = dot(delta.xz, float2(-tangent.y,tangent.x));
    float r = max(.001, .5 * (domain.logA0.w + domain.logA1.w));
    float gap = .25 * length((domain.logA1.xz + domain.logB1.xz) - (domain.logA0.xz + domain.logB0.xz));
    float seam = (1. - smoothstep(.5,.99,abs(x) / halfSpan))
               * (1. - smoothstep(.18,1.,abs(z) / max(gap,.001)))
               * (1. - smoothstep(.27,.96,abs(delta.y / r + .21)));
    float skinFilm = (1. - smoothstep(.08,.61,skin / r)) * smoothstep(-.86,.13,delta.y / r);
    if (seam + skinFilm <= 0.) return;
    float sweep = sin(18.*x + 12.*z + 6.7*t + phase);
    float twist = sin(59.*x - 37.*z - 9.3*t + 1.75*sweep);
    float splits = sin(102.*z + 41.*x + 14.1*t + 2.2*twist - phase);
    float jet = smoothstep(-.65,.91, .54*sweep + .71*twist + .59*splits);
    float dt = domain.origin.w;
    float source = supply * domain.options.y * (.12 + 1.47*jet*jet)
                 * (seam + .63*skinFilm);
    if((uint(domain.options.x)&8u)!=0u) {
        float3 grain=nearestFibre(p,domain.logA0,domain.logB0,domain.logA1,
                                  domain.logB1,domain.logA2,domain.logB2);
        float vent=ventPattern(grain.xy).x;
        // Air moving over a split lifts a thin jet. Hot joints keep
        // feeding even as adjacent facets briefly go dark.
        float pulse=.5+.5*sin(71.*grain.x+47.*grain.y+7.7*t+.82*twist);
        float open=vent*(.47+.93*pulse);
        float sheet=skinFilm*(.18+1.69*open);
        source=supply*domain.options.y*(.14+1.61*jet*jet)*(.75*seam+sheet);
    }
    float amount = 1. - exp(-27.*dt*source);
    f.x += (1. - f.x) * amount;
    f.y = max(f.y, .64 * (1. - exp(-145.*dt*source)));
    v.y += amount * (.23 + .66*jet - .48*v.y);
    v.xz += amount * float2(.23*splits, .29*twist);
    v.w = lerp(v.w, sin(117.*x - 92.*z + 16.*t + 1.6*sweep), amount);
}

[numthreads(8,4,4)]
void advectMain(uint3 c : SV_DispatchThreadID) {
    if (any(c >= uint3(domain.grid.xyz))) return;
    uint i = indexOf(c);
    float h = domain.grid.w, dt = domain.origin.w;
    float3 p = domain.origin.xyz + (float3(c) + .5) * h;
    float skin = min(cylinder(p, domain.logA0, domain.logB0),
                 min(cylinder(p, domain.logA1, domain.logB1), cylinder(p, domain.logA2, domain.logB2)));
    bool solid = skin <= 0.;
#ifdef PYRO_CUSTOM_DOMAIN
    solid = solid || domainSolid(p);
#endif
    if (solid) {
        velocityOut[i] = float4(0.,0.,0.,-2.);
        fieldOut[i] = 0.;
        return;
    }
    bool rolling = (uint(domain.options.x) & 4u) != 0u;
    float4 v = 0., f = 0.;
    if (domain.control.x > .01667) {
        float3 motion = velocityIn[i].xyz;
        if (rolling) {
            uint dy = uint(domain.grid.x), dz = dy * uint(domain.grid.y);
            float3 incoming = float3(domain.control.z,0.,0.);
            if (c.x > 0u) incoming.x = velocityIn[i-1].x;
            if (c.y > 0u) incoming.y = velocityIn[i-dy].y;
            if (c.z > 0u) incoming.z = velocityIn[i-dz].z;
            motion = .5 * (motion + incoming);
            // Estimate the velocity along a curved path when the departure
            // point is several cells away. Centre the trace between faces.
            float3 mid = float3(c) - motion * (.5 * dt / h);
            motion = transport(velocityIn, mid, false).xyz;
        }
        float3 back = float3(c) - motion * (dt / h);
        v = transport(velocityIn, back, false);
        f = transport(fieldIn, back, (uint(domain.options.x) & 1u) != 0u);
    }
    float t = domain.control.x, phase = seedPhase();
    float supply = saturate(domain.control.y);
#ifdef PYRO_CUSTOM_DOMAIN
    supply = seamFeed(p,t,supply,domain.host[5].z);
#endif
    if (supply > 0.) feed(p, skin, t, phase, supply, v, f);
#ifdef PYRO_CUSTOM_DOMAIN
    residualSource(p,skin,t,domain.control.y,domain.host[5].z,dt,v,f);
#endif

    // Fuel-rich cores burn more slowly. Newly formed hot soot continues
    // to radiate after the reaction while cooled soot stays in the air.
    float react = smoothstep(.12,.42,f.y) * (1. - .67*f.x);
    float spent = f.x * (1. - exp(-dt * 22. * react));
    f.x = (f.x - spent) * exp(-dt * .9);
    f.y = min(1.3, (f.y + 1.34*spent) * exp(-dt * 3.34 * domain.options.w));
    f.z = min(1., (f.z + spent*(.19 + .52*f.x)) * exp(-dt * .89));
    f.w = min(1.25, (f.w + 1.53*spent) * exp(-dt * 5.2));

    float activity = saturate(1.26*f.y + .8*f.z);
    float3 q = p - domain.origin.xyz;
    float3 stirring = (5.8 * activity) * eddies(q, t, phase, v.w);
    float crosswind = 6.7;
    if (rolling) {
        float plume = smoothstep(.015,.39,f.z + .42*f.y);
        stirring += 4.7 * plume * rolls(q,t,phase,v.w);
        // Cooler soot meanders above the reacting gas. The entrained
        // flow carries the tracer, so a change of direction travels up.
        float cold=smoothstep(.025,.16,f.z)*(1.-smoothstep(.08,.38,f.y));
        float a=6.9*q.y-5.3*t+phase+sin(7.*q.x-2.*t);
        float b=10.4*q.z+1.3*sin(5.2*q.y+2.2*t);
        stirring+=cold*float3(2.86*sin(a),-.92*cos(b),2.71*cos(a+.83*sin(b)));
        crosswind -= 3.8 * plume;
    }
    v.xyz += dt * (float3(0., 10.8*f.y - .37*f.z, 0.) + domain.options.z * stirring);
    v.xyz *= exp(-dt * .94);
    float targetWind = domain.control.z;
#ifdef PYRO_CUSTOM_DOMAIN
    targetWind *= windExposure(p);
#endif
    v.x = lerp(v.x, targetWind, 1. - exp(-dt * crosswind));
    v.w *= exp(-dt * .67);

    // Absorb scalar outflow near the open edges to prevent a clamped
    // departure sample from returning smoke after a gust reverses.
    float3 edge = min(float3(c), domain.grid.xyz - 1. - float3(c));
    float fade = smoothstep(0.,4.,min(edge.x,min(edge.y,edge.z)));
    fieldOut[i] = f * fade;
    velocityOut[i] = v;
}
