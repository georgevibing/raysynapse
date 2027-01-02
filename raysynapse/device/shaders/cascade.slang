// See raysynapse/render/outdoor.hpp. Each layer has a square footprint, D3D depth,
// and an identical light basis. Fade near its guard band to avoid clamped taps.
struct CascadeSample {
    float visible;
    float coverage;
};
CascadeSample directionalVisibility(DepthTexture2DArray shadowAtlas, SamplerComparisonState compareDepth,
                                  Transform lightSpace, float3 p, float3 n, float3 lightDirection,
                                  uint layer, float texel, float2 invResDepth) {
    float3 centre = lightSpace.apply(float4(p,1.)).xyz;
    float edge=max(abs(centre.x),abs(centre.y));
    CascadeSample s = {1.,0.};
    if (edge >= .998 || centre.z < 0. || centre.z > 1.) return s;
    s.coverage=1.-smoothstep(.78,.998,edge);
    float incidence=dot(n,lightDirection);
    float3 oriented=incidence<0.?-n:n;
    float sine=sqrt(saturate(1.-incidence*incidence));
    float3 receiver=p+oriented*(sine*texel*1.35);
    float3 clip=lightSpace.apply(float4(receiver,1.)).xyz;
    float2 uv=clip.xy*float2(.5,-.5)+.5;
    float depth=clip.z-(.15+sine*.55)*texel*invResDepth.y;
    // Rotated four-tap pattern, hardware bilinear PCF within each tap.
    float2 a=float2(.68,.24)*invResDepth.x;
    float2 b=float2(-a.y,a.x);
    float z=float(layer);
    s.visible=.25*(shadowAtlas.SampleCmpLevelZero(compareDepth,float3(uv+a,z),depth)+
                    shadowAtlas.SampleCmpLevelZero(compareDepth,float3(uv-a,z),depth)+
                    shadowAtlas.SampleCmpLevelZero(compareDepth,float3(uv+b,z),depth)+
                    shadowAtlas.SampleCmpLevelZero(compareDepth,float3(uv-b,z),depth));
    return s;
}
