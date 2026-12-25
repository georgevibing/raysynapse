// Quality::hostPictures for kit-check --painted. parameters: x = 0 reads the pictures and 1 works the same
// texels out, y = step of the pattern, z = 0 for texels, 1 for a filtered look through the texture
// coordinate and 2 for holes, w = 1 before anything was painted.
static const int SIDE = 64;

// The pattern that painted.hpp paints. Both must stay the same.
float4 first(int2 t, int step) {
    bool band = t.y >= 20 && t.y < 28, now = band && t.x >= step && t.x < step + 8;
    int v = now ? 230 : band && t.x < step ? 40 : ((t.x >> 3) ^ (t.y >> 3)) & 1 ? 128 : 64;
    return float4(v, 255 - v, t.x * 4, t.y * 4) / 255.;
}
float second(int2 t, int step) { return float((t.x * 3 + t.y * 5 + step * 2) & 255) / 255.; }

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    int2 t = clamp(int2(i.uv * SIDE), 0, SIDE - 1);
    int step = int(i.parameters.y);
    float4 a = i.parameters.x > 0 ? (i.parameters.w > 0 ? 0. : first(t, step)) : hostPicture0.Load(int3(t, 0));
    float b = i.parameters.x > 0 ? (i.parameters.w > 0 ? 0. : second(t, step)) : hostPicture1.Load(int3(t, 0)).r;
    if (i.parameters.z == 1) // Behind a condition a browser takes SampleLevel only.
        a = hostPicture0.SampleLevel(wrap, i.uv, 0);
    if (i.parameters.z == 2) {
        s.alpha = a.r > .8 ? 0. : 1.;
        return;
    }
    s.color = i.parameters.z == 1 ? a.rgb : float3(a.r, .5 * a.g + .5 * a.a, .5 * a.b + .5 * b);
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
