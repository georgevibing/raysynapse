// SPDX-License-Identifier: MIT
#if defined(FIELD_STEP)
float4 fieldStep(uint i, uint step, uint steps) {
    return fieldRead(i) + float4(float(step + 1), 1., fieldInput(0).x, float(i == 256));
}
#elif defined(FIELD_GRAPH)
void fieldKernel(uint i, uint kernel) {
    if (kernel == 0) {
        fieldScatterBits(0, i, 0u);
    } else if (kernel == 1) {
        fieldAdd(0, 0, 0, 1u);
    } else {
        float count = float(fieldBits(0, 0).x);
        fieldScatter(1, 0, float4(count, fieldInput(0).x, 1., 1.));
    }
}
#else
bool fieldShade(FieldRay ray, inout float3 radiance) {
    if (ray.pixel.y >= 64.) return false;
    float4 value = fieldRead(256);
    radiance = float3(value.x > 128. ? value.x / 512. : value.x / 8., value.y / 4., value.z);
    return true;
}
#endif
