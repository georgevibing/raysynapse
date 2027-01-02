// SPDX-License-Identifier: MIT
// One pixel for each instance that the passes of shaders/visibility.slang kept, in the row of its draw.
struct Item {
    float4 anchor : ANCHOR;
    float4 shape : SHAPE; // z holds the number of the instance.
};
float4 vsRows(Item item, uint row : SV_VertexID) : SV_Position {
    return float4((item.shape.z + .5) / 192. - 1., 1. - (float(row) + .5) / 2., 0., 1.);
}
float psRows() : SV_Target {
    return 1.;
}
