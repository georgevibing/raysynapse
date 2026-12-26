// One plain colour, and a hole in the upper half when parameters.w is 1.
#include "shared/half.slang"

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    if (i.parameters.w > 0 && upper(i)) discard;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return i.parameters.rgb; }
