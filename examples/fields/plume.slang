// A 2 m chamber with an open top. Two contiguous 48^3 arrays, X fastest.
// One float4 input (source time in seconds, 0, 0, 0), ten dispatches per tick.
static const uint plumeN = 48u;
static const uint plumeCells = plumeN * plumeN * plumeN;
static const uint3 plumeSize = uint3(plumeN, plumeN, plumeN);
static const float plumeDx = 2. / float(plumeN);
static const float plumeExtinction = 6.5;

#ifdef FIELD_STEP
// Layer A holds positive-face MAC velocities (m/s) and cell-centred smoke.
// Layer B holds scaled pressure, divergence, light and cell-centred heat.
// At the end of each tick replace divergence with density for one filtered
// volume fetch per ray step. Divergence is recomputed before the next solve.
static const int3 xAxis = int3(1,0,0);
static const int3 yAxis = int3(0,1,0);
static const int3 zAxis = int3(0,0,1);
static const int plumeLast = int(plumeN) - 1;

uint plumeIndex(int3 cell) {
    uint3 q = uint3(clamp(cell, int3(0), int3(plumeLast)));
    return q.x + plumeN * (q.y + plumeN * q.z);
}
float3 positiveFaces(int3 cell) {
    return fieldRead(plumeIndex(cell)).xyz;
}
float3 negativeFaces(int3 cell) {
    return float3(cell.x == 0 ? 0. : positiveFaces(cell-xAxis).x,
                  cell.y == 0 ? 0. : positiveFaces(cell-yAxis).y,
                  cell.z == 0 ? 0. : positiveFaces(cell-zAxis).z);
}
float3 cellVelocity(int3 cell) {
    return .5 * (positiveFaces(cell) + negativeFaces(cell));
}
float pressureAt(int3 cell) {
    // Zero pressure above the open lid. Clamp at the five solid faces
    // for zero normal pressure gradient (free slip).
    return cell.y > plumeLast ? 0. : fieldRead(plumeCells + plumeIndex(cell)).x;
}

float4 inject(int3 cell, bool auxiliary, float4 state) {
    const float dt = 1. / 60.;
    float3 q = float3(cell);
    float3 v = cellVelocity(cell);
    float3 back = q - v * (dt / plumeDx);
    float t = fieldInput(0u).x;
    float3 vent = float3(.29*sin(t*1.73), -.79, .21*sin(t*2.35));
    float3 d = (q + .5)*plumeDx - 1. - vent;
    float puff = .7 + .3*sin(7.*t + .6*sin(13.*t));
    float source = exp(-dot(d,d)*65.) * puff;
    float heat = fieldTrilinear(back, plumeSize, plumeCells).w * exp(-dt*1.45);
    heat = lerp(heat, 1., source*.62);
    if (auxiliary)
        return float4(state.x, 0., 0., heat);

    // Backtrace each velocity component on its own staggered lattice.
    // The sample and its origin both include the same half-cell shift.
    float3 ux = .5*(v + cellVelocity(cell+xAxis));
    float3 uy = .5*(v + cellVelocity(cell+yAxis));
    float3 uz = .5*(v + cellVelocity(cell+zAxis));
    float3 advected = float3(fieldTrilinear(q - ux*(dt/plumeDx), plumeSize, 0u).x,
                             fieldTrilinear(q - uy*(dt/plumeDx), plumeSize, 0u).y,
                             fieldTrilinear(q - uz*(dt/plumeDx), plumeSize, 0u).z);
    float smoke = fieldTrilinear(back, plumeSize, 0u).w * exp(-dt*.32);
    smoke = lerp(smoke, 1., source*.52);
    // A pulsing, rotating jet and buoyancy act only on the velocity.
    // The visible tracer rises and disperses through advection.
    float3 jet = float3(.34*cos(3.2*t)-3.*d.z, 1.2+.63*puff, .4*sin(4.5*t)+3.*d.x);
    advected = lerp(advected * exp(-dt*.25), jet, source*.42);
    advected.y += dt*(2.5*heat - .14*smoke);
    if (cell.x == plumeLast) advected.x = 0.;
    if (cell.z == plumeLast) advected.z = 0.;
    // Fade escaping tracer over the last few cells to avoid a cut plane.
    smoke *= 1. - .32*smoothstep(.82, 1., (q.y+.5)*plumeDx-1.);
    return float4(advected, smoke);
}

float4 fieldStep(uint index, uint step, uint steps) {
    bool auxiliary = index >= plumeCells;
    uint id = index % plumeCells;
    int3 cell = int3(id % plumeN, (id / plumeN) % plumeN, id / (plumeN*plumeN));
    float4 state = fieldRead(index);
    if (step == 0u)
        return inject(cell, auxiliary, state);
    if (step + 1u < steps) {
        if (!auxiliary) return state;
        if (step == 1u) {
            // Multiply divergence by dx. Store pressure as p*dt/(rho*dx)
            // so that both the Jacobi and gradient steps use unit spacing.
            float3 flux = positiveFaces(cell) - negativeFaces(cell);
            state.y = flux.x + flux.y + flux.z;
        } else {
            float sum = pressureAt(cell+xAxis) + pressureAt(cell-xAxis) +
                        pressureAt(cell+yAxis) + pressureAt(cell-yAxis) +
                        pressureAt(cell+zAxis) + pressureAt(cell-zAxis);
            state.x = lerp(state.x, (sum - state.y)/6., .84);
        }
        return state;
    }
    if (!auxiliary) {
        float3 next = float3(pressureAt(cell+xAxis), pressureAt(cell+yAxis), pressureAt(cell+zAxis));
        return float4(state.xyz - (next - pressureAt(cell)), state.w);
    }
    // Cache density and key transmittance in the voxel grid. The density
    // is unchanged by projection, so this pass can read it concurrently.
    float smoke = fieldRead(id).w;
    float column = .5 * smoke;
    int3 light = cell + int3(-1,1,-1);
    while (light.x >= 0 && light.y <= plumeLast && light.z >= 0) {
        column += fieldRead(plumeIndex(light)).w;
        light += int3(-1,1,-1);
    }
    return float4(state.x, smoke, exp(-plumeExtinction*plumeDx*sqrt(3.)*column), state.w);
}
#else
bool fieldShade(FieldRay ray, inout float3 radiance) {
    float2 span = fieldBox(ray, float3(-1.), float3(1.));
    if (span.x >= span.y) return false;
    // At most ceil(sqrt(12)/(.75*dx)) samples along the box diagonal.
    // Use an integer counter so rounding cannot stall distant rays.
    uint segments = uint(clamp(ceil((span.y-span.x) / (.75*plumeDx)), 1., 111.));
    float ds = (span.y - span.x) / float(segments);
    float transmittance = 1.;
    float3 scatter = 0.;
    for (uint i = 0u; i < segments && transmittance > .005; ++i) {
        float3 p = ray.origin + ray.direction * (span.x + (float(i)+.5)*ds);
        float3 cell = (p+1.) / plumeDx - .5;
        float4 medium = fieldTrilinear(cell, plumeSize, plumeCells);
        float alpha = 1. - exp(-plumeExtinction * medium.y * ds);
        float3 fill = float3(.095,.17,.28);
        float3 key = float3(1.32,1.10,.85) * medium.z;
        scatter += transmittance * alpha * (fill + key);
        transmittance *= 1. - alpha;
    }
    if (transmittance == 1.) return false;
    radiance = scatter + transmittance * radiance;
    return true;
}
#endif
