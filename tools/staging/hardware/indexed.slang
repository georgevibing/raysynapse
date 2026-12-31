// SPDX-License-Identifier: MIT
struct Pixel {
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
};

#ifdef PULLED
// The corners come from two buffers. The first three cover the picture with a background.
struct Corner {
    float x, y, red, green, blue;
};
[[vk::binding(0,0)]] StructuredBuffer<Corner> corners : register(t0);
[[vk::binding(1,0)]] StructuredBuffer<uint> order : register(t1);

[shader("vertex")]
Pixel pulledMain(uint id : SV_VertexID) {
    Pixel result;
    if (id < 3) {
        result.position = float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0.25, 1.0);
        result.color = float4(8, 16, 32, 64) / 255.0;
        return result;
    }
    const Corner corner = corners[order[id - 3]];
    result.position = float4(corner.x, corner.y, 0.25, 1.0);
    result.color = float4(corner.red, corner.green, corner.blue, 192.0 / 255.0);
    return result;
}
#endif

struct Input {
    float2 position : TEXCOORD0;
    float3 color : TEXCOORD1;
};

[shader("vertex")]
Pixel vertexMain(Input input) {
    Pixel result;
    result.position = float4(input.position, 0.25, 1.0);
    result.color = float4(input.color, 192.0 / 255.0);
    return result;
}

[shader("fragment")]
float4 fragmentMain(Pixel input) : SV_Target {
    return input.color;
}

#ifdef PACK
// Tight rows of four bytes for each texel.
[[vk::binding(0,0)]] Texture2D<float4> picture : register(t0);
[[vk::binding(1,0)]] RWStructuredBuffer<uint> packed : register(u0);

[shader("compute")] [numthreads(8, 8, 1)]
void pack(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    picture.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    const uint4 texel = uint4(round(picture.Load(int3(int2(id.xy), 0)) * 255.0));
    packed[id.y * width + id.x] = texel.r | texel.g << 8 | texel.b << 16 | texel.a << 24;
}
#endif
