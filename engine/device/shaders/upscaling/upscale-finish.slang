#include "upscale-bridge.slang"
#include "../display.slang"
[[vk::binding(3,0)]] Texture2D<float4> sharp : register(t2);
// The same borrowed per-view state as the stock linear resolve. Only psLinear
// reads it; direct display and mask programs need no binding for it.
[[vk::binding(5,0)]] StructuredBuffer<float4> exposureStates : register(t4);

float4 vsBridge(uint id:SV_VertexID):SV_Position {
    float2 xy=float2((id<<1u)&2u,id&2u);
    return float4(xy*float2(2,-2)+float2(-1,1),0,1);
}
float3 sharpColor(float2 position) {
    float3 value;
    if(bridge.fromFsr!=0u) value=sharp.Load(int3(int2(position),0)).rgb;
    else {
        // The spatial route needs no reconstruction allocation or history. Match
        // the scene's jittered sampling grid, then interpolate exposed linear RGB.
        float2 at=position*float2(bridge.renderSize)/float2(bridge.outputSize)
                  +frame.jitter.xy*float2(bridge.renderSize)-.5;
        int2 p=int2(floor(at));
        float2 f=frac(at);
        value=lerp(lerp(composedScene(p),composedScene(p+int2(1,0)),f.x),
                   lerp(composedScene(p+int2(0,1)),composedScene(p+1),f.x),f.y);
    }
    return value;
}

// The compact lens filter is the display-only gather from resolve.slang. Its
// radii, search pattern and visibility weights stay in output pixels. Only the
// depth/motion lookup returns to the jittered render grid; sharp RGB is already
// on the stable output grid and never receives another jitter offset.
static const uint OPTICS_SEARCH=8;
static const uint OPTICS_TAPS=16;
static const float OPTICS_BACKGROUND=131008.;

float opticsLimit() {return clamp(frame.optics.w,1.,32.);}
float4 opticsSurface(int2 pixel) {
    float2 at=(float2(pixel)+.5)*float2(bridge.renderSize)/float2(bridge.outputSize)
              +frame.jitter.xy*float2(bridge.renderSize);
    int2 p=clamp(int2(floor(at)),int2(0),int2(bridge.renderSize)-1);
    float4 mv=sceneMotion.Load(int3(p,0));
    // The FSR history lock channel is private. The sharp result carries the
    // nearest physical axial depth in engine units; zero is open background.
    float depth=bridge.fromFsr!=0u ? sharp.Load(int3(pixel,0)).a : mv.w;
    // Sky keeps its existing finite motion-depth sentinel for this lens gather
    // only. Its rotating-camera motion is valid even though sharp.a stays zero.
    if(depth<=0. && mv.w>0.) depth=mv.w;
    bool covered=depth>0.;
    float limit=opticsLimit();
    float radius=0.;
    if(frame.optics.y>0.) {
        float ratio=covered ? frame.optics.x/depth : 0.;
        radius=min(limit,frame.optics.y*abs(1.-ratio));
    }
    float2 streak=0;
    if(frame.optics.z>0. && covered && mv.z>0.) {
        // XY already excludes jitter and is current-to-previous top-left UV.
        // Preserve the old overflow guard, now using the display extent.
        streak=clamp(mv.xy*float2(bridge.outputSize),-4096.,4096.)*(.5*clamp(frame.optics.z,0.,8.));
        streak*=min(1.,limit/max(length(streak),1e-6));
    }
    return float4(streak,radius,covered ? min(depth,65504.) : OPTICS_BACKGROUND);
}
float opticsReach(float2 d,float4 surface) {
    float n=dot(surface.xy,surface.xy);
    float t=n>1e-6 ? clamp(dot(d,surface.xy)/n,-1.,1.) : 0.;
    return saturate(surface.z-length(d-surface.xy*t)+1.);
}
float2 opticsDisk(uint i,uint count,float spin) {
    float angle=float(i)*2.3999632+spin;
    return float2(cos(angle),sin(angle))*sqrt((float(i)+.5)/float(count));
}
float3 opticsGather(float2 origin,float3 center) {
    int2 last=int2(bridge.outputSize)-1;
    int2 home=clamp(int2(floor(origin)),int2(0),last);
    float4 own=opticsSurface(home);
    // The fixed display-grid pattern does not enter temporal history.
    float noise=frac(52.9829189*frac(dot(floor(origin),float2(.06711056,.00583715))));
    float spin=noise*6.2831853;
    float limit=opticsLimit();
    float2 streak=own.xy;
    float radius=own.z;
    for(uint i=0;i<OPTICS_SEARCH;++i) {
        float2 d=opticsDisk(i,OPTICS_SEARCH,spin)*limit;
        float4 near=opticsSurface(clamp(int2(floor(origin+d)),int2(0),last));
        if(near.w<own.w) {
            radius=max(radius,near.z);
            if(dot(near.xy,near.xy)>dot(streak,streak)) streak=near.xy;
        }
    }
    if(max(radius,length(streak))<.5) return center;
    float3 sum=0;
    for(uint i=0;i<OPTICS_TAPS;++i) {
        uint order=((i&1u)<<3u)|((i&2u)<<1u)|((i&4u)>>1u)|((i&8u)>>3u);
        float time=(float(order)+noise)*(2./float(OPTICS_TAPS))-1.;
        float2 d=opticsDisk(i,OPTICS_TAPS,spin)*radius+streak*time;
        int2 p=clamp(int2(floor(origin+d)),int2(0),last);
        if(all(p==home)) {
            sum+=center;
            continue;
        }
        float4 tap=opticsSurface(p);
        float behind=saturate((tap.w-own.w)*20./own.w);
        float weight=lerp(opticsReach(d,tap),opticsReach(d,own),behind);
        if(weight<=0.) {
            sum+=center;
            continue;
        }
        // Rejected coverage returns to the centre, so weights still sum to one.
        sum+=lerp(center,sharpColor(float2(p)+.5),weight);
    }
    return sum/float(OPTICS_TAPS);
}
float3 opticalBloom(int2 pixel,float bloomExposureScale) {
    int2 size=int2(bridge.outputSize);
    float3 sum=0;
    // Keep the existing reflected edge handling and two-pixel local kernel.
    // Extraction reads the sharp output, before either lens effect.
    [unroll] for(int y=-2;y<=2;++y) {
        [unroll] for(int x=-2;x<=2;++x) {
            int2 p=int2(bloomIndex(pixel.x+x,size.x),bloomIndex(pixel.y+y,size.y));
            float3 c=max(0,sharpColor(float2(p)+.5)*(frame.ambientExposure.w*bloomExposureScale));
            float peak=max(c.r,max(c.g,c.b));
            sum+=c*(bloomGain(peak)*bloomWeight(x)*bloomWeight(y));
        }
    }
    return sum;
}
float4 finishColor(float2 position,float bloomExposureScale) {
    float3 value=sharpColor(position);
    bool ordinary=frame.finishBloom.y<.5 && frame.reserved[0].y<=0.;
    [branch] if(ordinary && (frame.optics.y>0. || frame.optics.z>0.)) value=opticsGather(position,value);
    value=max(value*frame.ambientExposure.w,0.);
    float luminance=dot(value,float3(.2126,.7152,.0722));
    [branch] if(ordinary && frame.finishBloom.z>0. && frame.finishBloom.x>0.)
        value+=opticalBloom(int2(position),bloomExposureScale)*(frame.finishBloom.x*.25/bloomExposureScale);
    // OutputPass meters this alpha. Physical axial depth remains in sharp.a for
    // later scene readers; neither display target alpha nor FSR history is depth.
    return float4(value,luminance);
}
float4 psLinear(float4 position:SV_Position):SV_Target0 {
    float bloomExposureScale=1.;
    // Match the stock resolve: a positive temporal.w marks adaptation without
    // a cut. The prior displayed GPU gain can be newer than CPU pre-exposure.
    float4 state=exposureStates[0];
    if(frame.temporal.w>0. && state.w>0. && frame.reserved[1].x>0.)
        bloomExposureScale=state.y/frame.reserved[1].x;
    return finishColor(position.xy,bloomExposureScale);
}
float4 psDisplay(float4 position:SV_Position):SV_Target0 {
    float3 value=finishColor(position.xy,1.).rgb;
    return float4(frame.finishBloom.z<=0.?toDisplay(value):toFinishedDisplay(value,frame.finishTone),1);
}
