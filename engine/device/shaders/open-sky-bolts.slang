// Draws a bolt of lightning over the scene with additive blending. The depth test hides what stands behind surfaces.
// Its part inside of the cloud has faded already: see gpu::detail::boltPieces.
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#include "open-sky-bolt.slang"
#ifdef WEB
[[vk::binding(1,1)]] StructuredBuffer<BoltPiece> pieces;
#else
StructuredBuffer<BoltPiece> pieces : register(t1);
#endif
BoltCorner vsOpenBolts(uint id:SV_VertexID,uint number:SV_InstanceID) {
    BoltPiece p=pieces[number];
    float4 a=frame.vp.apply(float4(p.from.xyz+sky.eye.xyz,1)), b=frame.vp.apply(float4(p.to.xyz+sky.eye.xyz,1));
    return boltCorner(p,id,a,b,frame.screen.xy,2.*length(sky.up.xyz)*frame.screen.w);
}
struct BoltResult { float4 hdr:SV_Target0; };
BoltResult psOpenBolts(BoltCorner i) {
    BoltResult o;
    o.hdr=float4(min(skyColour(i.light.rgb)*(boltShape(i.position.xy,i.ends,i.light.w)*sky.clock.w*frame.reserved[1].w),60000.),0);
    return o;
}
