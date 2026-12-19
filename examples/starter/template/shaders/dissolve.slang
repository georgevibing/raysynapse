// Burn a mesh away along a noise pattern with a glowing edge. Its shadow dissolves too.
// parameters: x = amount from 0 (whole) to 1 (gone), y = pattern cells per metre, z = edge glow.
float hash(float3 p) {
    p = frac(p * .1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}
float noise(float3 p) {
    float3 cell = floor(p), f = frac(p);
    f = f * f * (3 - 2 * f);
    float4 low = float4(hash(cell), hash(cell + float3(1, 0, 0)), hash(cell + float3(0, 1, 0)),
                        hash(cell + float3(1, 1, 0)));
    float4 high = float4(hash(cell + float3(0, 0, 1)), hash(cell + float3(1, 0, 1)),
                         hash(cell + float3(0, 1, 1)), hash(cell + float3(1, 1, 1)));
    float4 z = lerp(low, high, f.z);
    float2 y = lerp(z.xy, z.zw, f.y);
    return lerp(y.x, y.y, f.x);
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float amount = i.parameters.x;
    if (amount <= 0) return;
    float3 p = i.local * i.parameters.y;
    float pattern = noise(p) * .7 + noise(p * 2.7) * .3;
    float left = pattern - amount * 1.05;
    if (left < 0 || amount >= 1) discard;
    s.emissive += float3(1, .32, .06) * (i.parameters.z * (1 - smoothstep(0, .06, left)));
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
