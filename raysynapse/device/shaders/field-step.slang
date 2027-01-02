#define FIELD_STEP 1
struct FieldDispatch { uint4 counts; };
[[vk::binding(0,0)]] ConstantBuffer<FieldDispatch> dispatchInfo : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float4> fieldInputs : register(t0);
[[vk::binding(2,0)]] StructuredBuffer<float4> fieldState : register(t1);
[[vk::binding(3,0)]] RWStructuredBuffer<float4> fieldNext : register(u0);

uint fieldInputCount() {return dispatchInfo.counts.x;}
uint fieldCount() {return dispatchInfo.counts.y;}
#include "field-data.slang"
#include "field-user.slang"

[numthreads(64,1,1)]
void csField(uint3 id:SV_DispatchThreadID) {
    if(id.x>=fieldCount()) return;
    fieldNext[id.x]=fieldStep(id.x,dispatchInfo.counts.z,dispatchInfo.counts.w);
}
