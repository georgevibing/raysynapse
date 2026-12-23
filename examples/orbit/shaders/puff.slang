// SPDX-License-Identifier: MIT
// Steam. A ball that is dense in the middle, torn by drifting noise and gone at its rim.
// parameters.xyz point to the eye. Map: orm = the foam pattern of the water in red, noise in green.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float facing = saturate(dot(normalize(i.normal), normalize(i.parameters.xyz)));
    float2 p = i.position.xz + i.position.y * float2(.3, -.7);
    float torn = orm.Sample(wrap, p * .9).g * .7 + orm.Sample(wrap, p * 2.1).g * .5;
    float body = saturate(facing * facing * 1.25 - .12 - torn * .62);
    s.alpha *= body * body * (3 - 2 * body);
    s.normal = normalize(i.normal * .5 + float3(-.4, 1, -.2));
    s.roughness = 1;
    s.emissive = .10;
    s.metallic = 0;
    s.occlusion = 1;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
