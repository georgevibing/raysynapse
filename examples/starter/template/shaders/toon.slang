// Flat bands with a bright rim.
// parameters: x = number of bands, y = rim strength.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.roughness = 1;
    s.metallic = 0;
}

// lit already contains every light, shadow and bounce, after exposure.
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float3 luma = float3(.2126, .7152, .0722);
    float bands = max(i.parameters.x, 1);
    float light = dot(lit, luma) / max(dot(s.color, luma), .001);
    float stepped = (floor(saturate(light) * bands) + .5) / bands;
    float rim = smoothstep(.62, .7, 1 - saturate(dot(s.normal, view))) * i.parameters.y;
    return s.color * (stepped + rim * stepped);
}
