// SPDX-License-Identifier: MIT
// One colour over the whole viewport, for the last pass of a host.
float4 vsMark(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3. : -1., id == 2 ? 3. : -1., 0., 1.);
}
float4 psMark() : SV_Target {
    return float4(0., 1., 1., 1.);
}
