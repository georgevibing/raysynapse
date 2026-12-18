// Each instance covers the same pixel. The nearest instance must win.
struct Record { float4 positionAge, velocityLife, priorSize, style; };
StructuredBuffer<Record> slots : register(t0);
StructuredBuffer<uint2> order : register(t1);
struct Output {
    float4 position : SV_Position;
    float4 value : COLOR0;
};
Output probeVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    Output result;
    result.position = float4(vertex == 1 ? 3. : -1., vertex == 2 ? 3. : -1., 0., 1.);
    result.value = slots[order[instance].y].style;
    return result;
}
float4 probePS(Output input) : SV_Target {
    return input.value;
}
