// wave.slang without materialVertex, for the cost comparison in cost.hpp.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.color *= .75 + .25 * sin(6.2831853 * 3 * i.uv.y);
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
