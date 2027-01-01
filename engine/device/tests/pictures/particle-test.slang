// SPDX-License-Identifier: MIT
// Each indirect instance covers the same pixel. Stable far-to-near order
// leaves the colour of the nearest slot, regardless of upload order.
struct Particle { float4 positionAge, velocityLife, priorSize, style; };
[[vk::binding(0,0)]] StructuredBuffer<Particle> pool;
[[vk::binding(1,0)]] StructuredBuffer<uint2> order;
struct Probe {
    float4 clip : SV_Position;
    float4 color : COLOR0;
};
Probe vsParticle(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    Probe p;
    p.clip = float4(vertex == 1 ? 3. : -1., vertex == 2 ? 3. : -1., 0., 1.);
    p.color = pool[order[instance].y].style;
    return p;
}
float4 psParticle(Probe p) : SV_Target {
    return p.color;
}

// A square around the place of each particle, in clip space.
Probe vsSprite(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    Particle s = pool[order[instance].y];
    float2 corner = float2(vertex == 1 || vertex == 2 || vertex == 4 ? 1. : -1., vertex == 2 || vertex >= 4 ? 1. : -1.);
    Probe p;
    p.clip = float4(s.positionAge.xy + corner * s.priorSize.w, .5, 1.);
    p.color = s.style;
    return p;
}
