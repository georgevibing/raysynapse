// The display pass's bloomGlow (raysynapse/device/shaders/output.slang) at every pixel, for the
// schema-3 probe. Reads the level sum of the production pyramid (bloom.slang).
#define DISPLAY 1
#include "raysynapse/device/shaders/output.slang"

[[vk::binding(7,0)]] RWStructuredBuffer<float4> glowField : register(u0);

[numthreads(8,8,1)]
void csGlow(uint3 id:SV_DispatchThreadID) {
    uint w=output.view.y,h=output.view.z;
    if(id.x>=w||id.y>=h) return;
    glowField[id.y*w+id.x]=float4(bloomGlow(float2(id.xy)+.5),1);
}
