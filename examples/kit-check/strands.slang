// Alpha tested against noise that follows the pixel size, as hair cards do. Two programs round such
// noise differently, so a renderer that draws depth first must not cut a second time.
float strandNoise(float3 p) {
    float2 a = frac(p.xy * float2(.1031, .1030) + p.z * .0973);
    a += dot(a, a.yx + 33.33);
    return frac((a.x + a.y) * (a.x * 57.13 + 1.37));
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float size = max(length(ddx(i.local)), length(ddy(i.local)));
    float scale = exp2(round(log2(1 / max(size, 1e-6))));
    s.alpha = strandNoise(floor(scale * i.local)) < .8 ? 1 : 0;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
