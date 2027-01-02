// Distance of the opaque scene along the view, in metres, for behind.slang. The depth target of the camera pass cannot
// be read while the surfaces that need it are drawn. Two halves keep about 22 bits: red holds the rounded value and
// green the remainder. At 4 samples the farthest surface counts, because the nearer one covers pixels of its own.
#include "types.slang"
#include "constants.slang"
#ifdef MULTISAMPLED
[[vk::binding(1,0)]] Texture2DMS<float> depthImage : register(t1);
#else
[[vk::binding(1,0)]] Texture2D<float> depthImage : register(t1);
#endif

float4 psBehind(float4 position : SV_Position) : SV_Target0 {
    int2 p=int2(position.xy);
    float3 z=float3(frame.vp.x.z,frame.vp.y.z,frame.vp.z.z), w=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
    float size=dot(w,w);
    bool parallel=size==0.;
    // Perspective: the depth value is a + b / distance. Orthographic: a + b * distance.
    float a=parallel ? dot(z,frame.eyeTime.xyz)+frame.vp.w.z : dot(z,w)/size;
    float b=parallel ? length(z) : frame.vp.w.z-a*frame.vp.w.w;
    bool falls=!parallel && b>0.; // Quality::reversedDepth.
#ifdef MULTISAMPLED
    float value=0., low=1., high=0.;
    [unroll] for(int k=0;k<4;++k) {
        float one=depthImage.Load(p,k);
        value+=.25*one;
        low=min(low,one);
        high=max(high,one);
    }
    float last=falls ? low : high, first=falls ? high : low;
#else
    float value=depthImage.Load(int3(p,0));
    float last=value, first=value;
#endif
    #define AWAY(v) (parallel ? ((v)-a)/b : b/((v)-a))
    bool empty=falls ? last<=0. : last>=1.;
    float far=empty ? 65504. : clamp(AWAY(last),0.,65504.);
    // The samples of one surface are averaged. Samples of two surfaces are not.
    if(!empty && far-AWAY(first)<.02*far) far=AWAY(value);
    float whole=halfPart(far).x;
    return float4(whole,far-whole,0.,1.);
}
