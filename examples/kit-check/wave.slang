// Test fixture for kit-check. Moves every vertex along mesh +Y by a travelling sine:
//   y += x * sin(y * mesh x - z * time + w)
// parameters: x = amplitude in metres, y = radians per metre, z = radians per second, w = phase.
// With y = z = 0 and w = pi/2 it shifts the whole mesh by x.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    v.position.y += i.parameters.x * sin(i.parameters.y * i.position.x - i.parameters.z * i.time + i.parameters.w);
}

// Soft bands across the strip move with the surface, so the temporal check can see history
// taken from the wrong place. They stay under 6 codes per pixel, below the check's edge test.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.color *= .75 + .25 * sin(6.2831853 * 3 * i.uv.y);
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
