// Local, Y-up buoyant gas. One fixed step = advect, divergence, pressure
// sweeps, project. See docs/pyro.md for the ping-pong and boundary rules.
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
[[vk::binding(0,0)]] ConstantBuffer<PyroParams> pyro : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float4> velocityIn : register(t1);
[[vk::binding(2,0)]] StructuredBuffer<float4> fieldIn : register(t2);
[[vk::binding(3,0)]] RWStructuredBuffer<float4> velocityOut : register(u3);
[[vk::binding(4,0)]] RWStructuredBuffer<float4> fieldOut : register(u4);
[[vk::binding(5,0)]] StructuredBuffer<float2> pressureIn : register(t5);
[[vk::binding(6,0)]] RWStructuredBuffer<float2> pressureOut : register(u6);

uint indexOf(uint3 c) {
    uint3 n = uint3(pyro.grid.xyz);
    return c.x + n.x * (c.y + n.y * c.z);
}
// Signed distance with flat ends. The radius is constant on one segment.
float cylinder(float3 p, float4 a, float4 b) {
    float3 axis = b.xyz - a.xyz;
    float span = max(length(axis), 1.e-6);
    float3 radial = p - a.xyz;
    float t = dot(radial, axis) / span;
    float2 d = float2(length(radial - axis * (t / span)) - a.w, max(-t, t - span));
    return min(0., max(d.x, d.y)) + length(max(d, 0.));
}

// Trilinear departure sample. For a quadratic field, subtract the exact
// linear interpolation error in each axis, then enforce donor extrema.
float4 transport(StructuredBuffer<float4> data, float3 back, bool correct) {
    float3 q = clamp(back, 0., pyro.grid.xyz - 1.);
    uint3 c = min(uint3(q), uint3(pyro.grid.xyz) - 2u);
    float3 w = q - float3(c);
    uint dy = uint(pyro.grid.x), dz = dy * uint(pyro.grid.y);
    uint a = indexOf(c), b = a + dy, d = a + dz, e = d + dy;
    float4 a0 = data[a], a1 = data[a+1], b0 = data[b], b1 = data[b+1];
    float4 d0 = data[d], d1 = data[d+1], e0 = data[e], e1 = data[e+1];
    float4 value = lerp(lerp(lerp(a0,a1,w.x), lerp(b0,b1,w.x), w.y),
                        lerp(lerp(d0,d1,w.x), lerp(e0,e1,w.x), w.y), w.z);
    if (correct) {
        uint3 m = clamp(uint3(q + .5), 1u, uint3(pyro.grid.xyz) - 2u);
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

float seedPhase() {
    uint h = uint(pyro.control.w) + 0x9e3779b9u;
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
    float3 centre = .25 * (pyro.logA0.xyz + pyro.logB0.xyz + pyro.logA1.xyz + pyro.logB1.xyz);
    float3 axis = pyro.logB0.xyz - pyro.logA0.xyz;
    float halfSpan = max(.5 * length(axis.xz), .001);
    float2 tangent = axis.xz / (2. * halfSpan);
    float3 delta = p - centre;
    float x = dot(delta.xz, tangent);
    float z = dot(delta.xz, float2(-tangent.y,tangent.x));
    float r = max(.001, .5 * (pyro.logA0.w + pyro.logA1.w));
    float gap = .25 * length((pyro.logA1.xz + pyro.logB1.xz) - (pyro.logA0.xz + pyro.logB0.xz));
    float seam = (1. - smoothstep(.5,.99,abs(x) / halfSpan))
               * (1. - smoothstep(.18,1.,abs(z) / max(gap,.001)))
               * (1. - smoothstep(.27,.96,abs(delta.y / r + .21)));
    float skinFilm = (1. - smoothstep(.08,.61,skin / r)) * smoothstep(-.86,.13,delta.y / r);
    if (seam + skinFilm <= 0.) return;
    float sweep = sin(18.*x + 12.*z + 6.7*t + phase);
    float twist = sin(59.*x - 37.*z - 9.3*t + 1.75*sweep);
    float splits = sin(102.*z + 41.*x + 14.1*t + 2.2*twist - phase);
    float jet = smoothstep(-.65,.91, .54*sweep + .71*twist + .59*splits);
    float dt = pyro.origin.w;
    float source = supply * pyro.options.y * (.12 + 1.47*jet*jet)
                 * (seam + .63*skinFilm);
    float amount = 1. - exp(-27.*dt*source);
    f.x += (1. - f.x) * amount;
    f.y = max(f.y, .64 * (1. - exp(-145.*dt*source)));
    v.y += amount * (.23 + .66*jet - .48*v.y);
    v.xz += amount * float2(.23*splits, .29*twist);
    v.w = lerp(v.w, sin(117.*x - 92.*z + 16.*t + 1.6*sweep), amount);
}

[numthreads(8,4,4)]
void advectMain(uint3 c : SV_DispatchThreadID) {
    if (any(c >= uint3(pyro.grid.xyz))) return;
    uint i = indexOf(c);
    float h = pyro.grid.w, dt = pyro.origin.w;
    float3 p = pyro.origin.xyz + (float3(c) + .5) * h;
    float skin = min(cylinder(p, pyro.logA0, pyro.logB0),
                 min(cylinder(p, pyro.logA1, pyro.logB1), cylinder(p, pyro.logA2, pyro.logB2)));
    bool solid = skin <= 0.;
#ifdef PYRO_CUSTOM_DOMAIN
    solid = solid || domainSolid(p);
#endif
    if (solid) {
        velocityOut[i] = float4(0.,0.,0.,-2.);
        fieldOut[i] = 0.;
        return;
    }
    bool rolling = (uint(pyro.options.x) & 4u) != 0u;
    float4 v = 0., f = 0.;
    if (pyro.control.x > .01667) {
        float3 motion = velocityIn[i].xyz;
        if (rolling) {
            uint dy = uint(pyro.grid.x), dz = dy * uint(pyro.grid.y);
            float3 incoming = float3(pyro.control.z,0.,0.);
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
        f = transport(fieldIn, back, (uint(pyro.options.x) & 1u) != 0u);
    }
    float t = pyro.control.x, phase = seedPhase();
    float supply = saturate(pyro.control.y);
#ifdef PYRO_CUSTOM_DOMAIN
    supply = seamFeed(p,t,supply,pyro.host[5].z);
#endif
    if (supply > 0.) feed(p, skin, t, phase, supply, v, f);
#ifdef PYRO_CUSTOM_DOMAIN
    residualSource(p,skin,t,pyro.control.y,pyro.host[5].z,dt,v,f);
#endif

    // Fuel-rich cores burn more slowly. Newly formed hot soot continues
    // to radiate after the reaction while cooled soot stays in the air.
    float react = smoothstep(.12,.42,f.y) * (1. - .67*f.x);
    float spent = f.x * (1. - exp(-dt * 22. * react));
    f.x = (f.x - spent) * exp(-dt * .9);
    f.y = min(1.3, (f.y + 1.34*spent) * exp(-dt * 3.34 * pyro.options.w));
    f.z = min(1., (f.z + spent*(.19 + .52*f.x)) * exp(-dt * .89));
    f.w = min(1.25, (f.w + 1.53*spent) * exp(-dt * 5.2));

    float activity = saturate(1.26*f.y + .8*f.z);
    float3 q = p - pyro.origin.xyz;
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
    v.xyz += dt * (float3(0., 10.8*f.y - .37*f.z, 0.) + pyro.options.z * stirring);
    v.xyz *= exp(-dt * .94);
    float targetWind = pyro.control.z;
#ifdef PYRO_CUSTOM_DOMAIN
    targetWind *= windExposure(p);
#endif
    v.x = lerp(v.x, targetWind, 1. - exp(-dt * crosswind));
    v.w *= exp(-dt * .67);

    // Absorb scalar outflow near the open edges to prevent a clamped
    // departure sample from returning smoke after a gust reverses.
    float3 edge = min(float3(c), pyro.grid.xyz - 1. - float3(c));
    float fade = smoothstep(0.,4.,min(edge.x,min(edge.y,edge.z)));
    fieldOut[i] = f * fade;
    velocityOut[i] = v;
}

// Positive-face fluxes share one owner. Backward difference of these
// fluxes composed with a forward gradient gives a six-point Laplacian.
// The temporary velocity marker -2 never appears in the projected field.
static const float SOLID = -1000.;
[numthreads(8,4,4)]
void divergenceMain(uint3 c : SV_DispatchThreadID) {
    uint3 n = uint3(pyro.grid.xyz);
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
    float3 incoming = float3(pyro.control.z,0.,0.);
    if (c.x > 0u) incoming.x = velocityIn[i-1].x;
    if (c.y > 0u) incoming.y = velocityIn[i-dy].y;
    if (c.z > 0u) incoming.z = velocityIn[i-dz].z;
    // Pressure is scaled by dt / (density * cell size). The source term
    // allows expansion where fuel and a hot reaction front coexist.
    float4 f = fieldIn[i];
    float expansion = pyro.grid.w * 5.2 * f.x * smoothstep(.14,.72,f.y);
    // Slot 1 contains the penultimate sweep from the last tick. Damping
    // reduces the error from sudden changes in airflow. Never reuse on reset.
    float initial = 0.;
    if (pyro.control.x > .01667 && (uint(pyro.options.x) & 2u) != 0u)
        initial = .35 * pressureIn[i].x;
    pressureOut[i] = float2(initial, dot(flux - incoming, float3(1.)) - expansion);
}

float neighbor(uint i, float centre) {
    float2 p = pressureIn[i];
    return p.y == SOLID ? centre : p.x;
}
[numthreads(8,4,4)]
void pressureMain(uint3 c : SV_DispatchThreadID) {
    uint3 n = uint3(pyro.grid.xyz);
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
    uint3 n = uint3(pyro.grid.xyz);
    if (any(c >= n)) return;
    uint i = indexOf(c), dy = n.x, dz = n.x*n.y;
    float2 p = pressureIn[i];
    float4 v = velocityIn[i];
    if (p.y != SOLID) {
        if (c.x + 1u < n.x) v.x = projectFace(i+1,v.x,p.x); else v.x += p.x;
        if (c.y + 1u < n.y) v.y = projectFace(i+dy,v.y,p.x); else v.y += p.x;
        if (c.z + 1u < n.z) v.z = projectFace(i+dz,v.z,p.x); else v.z += p.x;
        v.xyz *= min(1., 4. / max(.001,length(v.xyz)));
    } else {
        v = 0.;
    }
    velocityOut[i] = v;
    fieldOut[i] = fieldIn[i];
}
