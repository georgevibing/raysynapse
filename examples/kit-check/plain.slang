// The least a host surface shader can do, for kit-check --baked.
void materialSurface(MaterialInput i, inout MaterialSurface s) {}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
