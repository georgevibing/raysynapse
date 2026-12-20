// One buffer avoids writable/read-only aliases on WebGPU. A binding is
// (base record, record count, access, reserved). Offsets are in float4s.
#define FIELD_GRAPH 1
struct FieldGraphDispatch {
    uint4 words;
    uint4 ranges[12];
};
[[vk::binding(0,0)]] ConstantBuffer<FieldGraphDispatch> dispatchInfo : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<float4> fieldInputs : register(t0);
[[vk::binding(2,0)]] RWStructuredBuffer<Atomic<uint>> fieldArena : register(u0);

uint fieldInputCount() {return dispatchInfo.words.x;}
float4 fieldInput(uint index) {return fieldInputs[min(index,fieldInputCount()-1u)];}
uint fieldLanes() {return dispatchInfo.words.w;}
uint4 fieldRange(uint slot) {
    return slot<12u ? dispatchInfo.ranges[min(slot,11u)] : uint4(0);
}
uint fieldLength(uint slot) {return fieldRange(slot).y;}

// Never clamp a bad scatter to an unrelated particle or cell. Word atomics
// do not publish a multiword record. Read it in a later dependent dispatch.
uint4 fieldBits(uint slot,uint index) {
    uint4 r=fieldRange(slot);
    if(r.z!=1u || index>=r.y) return 0u;
    uint base=4u*(r.x+index);
    return uint4(fieldArena[base].load(),fieldArena[base+1u].load(),
                 fieldArena[base+2u].load(),fieldArena[base+3u].load());
}
float4 fieldRead(uint slot,uint index) {return asfloat(fieldBits(slot,index));}
void fieldScatterBits(uint slot,uint index,uint4 value) {
    uint4 r=fieldRange(slot);
    if(r.z!=2u || index>=r.y) return;
    uint base=4u*(r.x+index);
    fieldArena[base].store(value.x);
    fieldArena[base+1u].store(value.y);
    fieldArena[base+2u].store(value.z);
    fieldArena[base+3u].store(value.w);
}
void fieldScatter(uint slot,uint index,float4 value) {
    fieldScatterBits(slot,index,asuint(value));
}
// Atomic fetch-add modulo 2^32. Signed fixed point uses two's complement.
// The returned old value can also allocate an append index.
uint fieldAdd(uint slot,uint index,uint channel,uint value) {
    uint4 r=fieldRange(slot);
    if(r.z!=3u || index>=r.y || channel>=4u) return 0xffffffffu;
    return fieldArena[4u*(r.x+index)+channel].add(value);
}
#include "field-user.slang"

[numthreads(64,1,1)]
void csField(uint3 id:SV_DispatchThreadID) {
    if(id.x<fieldLanes()) fieldKernel(id.x,dispatchInfo.words.z);
}
