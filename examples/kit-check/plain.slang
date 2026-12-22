// The least a host surface shader can do, for kit-check --baked. parameters.x takes stored bounce away.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.baked = 1. - i.parameters.x;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
