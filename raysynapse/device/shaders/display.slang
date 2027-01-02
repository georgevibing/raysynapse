// Scalar functions also run in the portable device tests.
float shoulderGain(float peak) {
    // (p+.15)/(p*p+.7*p+.25), divided through by (p+1)^2 to avoid HDR overflow.
    float s=1.f/(1.f+peak);
    float v=peak*s;
    return s*(v+.15f*s)/(v*(v+.7f*s)+.25f*s*s);
}
float highlightFade(float peak) {
    float x=max(0.f,(peak-1.f)/(peak+5.f));
    return .5f*x*x*(3.f-2.f*x);
}
float contrastLuma(float y,float contrast) {
    // Both branches have slope 'contrast' at the pivot. Keep white and black fixed.
    if(contrast==1.f || y<=0.f || y>=1.f) return y;
    const float pivot=.18f;
    if(y<=pivot) return pivot*pow(y/pivot,contrast);
    return 1.f-(1.f-pivot)*pow((1.f-y)/(1.f-pivot),contrast);
}
float chromaGain(float y,float target,float lo,float hi,float saturation) {
    // Bound a single scale in RGB so gamut compression preserves the hue direction.
    float gain=saturation*(target/max(y,1e-12f));
    float low=target/max(y-lo,1e-12f);
    float high=(1.f-target)/max(hi-y,1e-12f);
    return min(gain,min(low,high));
}
float bloomGain(float peak) {
    // Soft knee around 1, with the extracted peak asymptotically bounded by 8.
    float soft=clamp(peak-.5f,0.f,1.f);
    float excess=max(peak-1.f,.5f*soft*soft);
    return (excess/(1.f+excess*.125f))/max(peak,1e-6f);
}
// The input to the knee is the radiance of the covered portion. Multiply
// the returned gain by the original premultiplied colour to retain area.
float coveredGain(float premultipliedPeak,float coverage) {
    return coverage>0.f ? bloomGain(premultipliedPeak/max(coverage,1e-8f)) : 0.f;
}
// Keep full history for good reprojections and reach zero at the existing cutoff.
float historySupport(float relativeError) {
    float x=clamp(2.f-2.f*relativeError,0.f,1.f);
    return x*x*(3.f-2.f*x);
}
float bloomWeight(int offset) {
    int d=abs(offset);
    return (d==0 ? 6.f : d==1 ? 4.f : 1.f)/16.f;
}
int bloomIndex(int i,int extent) {
    // Reflect the two pixels outside each edge, including one-pixel targets.
    i=max(i,-1-i);
    return max(0,min(i,2*extent-1-i));
}
// Output pass. Keep the SDR curve s and lift only its top toward the headroom
// W = peak / paper white: h = s * (1 + (W - 1) * s^3), applied to the brightest
// channel. W = 1 is the SDR curve, a metered card moves by under 1% at a
// 1000-nit peak and 203-nit paper white, h reaches W as s
// reaches 1 and more headroom never darkens a value. Contrast grading pivots in
// paper-white units and leaves values above paper white alone. Grey values only;
// the shader applies the same steps per colour.
float outputLift(float sdr,float headroom) {
    float s=min(max(sdr,0.f),1.f);
    return 1.f+(headroom-1.f)*s*s*s;
}
float outputGrey(float exposed,float filmic,float contrast,float headroom) {
    float n=max(exposed,0.f);
    float s=min(max(filmic>.5f ? n*shoulderGain(n) : n/(1.f+n),0.f),1.f);
    float mapped=s*outputLift(s,headroom);
    return mapped<1.f ? contrastLuma(mapped,contrast) : mapped;
}
// Extended sRGB transfer for the float browser canvas. Monotonic above 1.
float srgbEncode(float linear) {
    float x=max(linear,0.f);
    return x<=.0031308f ? 12.92f*x : 1.055f*pow(x,1.f/2.4f)-.055f;
}
float srgbDecode(float encoded) {
    float x=max(encoded,0.f);
    return x<=.04045f ? x/12.92f : pow((x+.055f)/1.055f,2.4f);
}

// Keep the low end on the original peak curve until near the maximum of
// shoulderGain. Above it let Rec.709 luminance drive the shoulder.
float shoulderValue(float y,float peak,float contrast,float headroom) {
    float gain=shoulderGain(min(peak,max(.25f,y)));
    float value=min(headroom,max(0.f,y*gain*outputLift(peak*gain,headroom)));
    return value<1.f ? contrastLuma(value,contrast) : value;
}
// Preserve hue along the Rec.709 grey axis. The first 75% of the
// available range stays linear. Above it approach white smoothly.
float shoulderChroma(float desired,float limit) {
    if(desired<=.75f*limit) return desired;
    return limit*(1.f-.0625f*limit/max(desired-.5f*limit,1e-12f));
}
#ifndef __cplusplus
// Both targets are UNORM. Apply display encoding exactly once.
float3 linearToSrgb(float3 mapped) {
    mapped=saturate(mapped);
    return select(mapped<=.0031308,12.92*mapped,1.055*pow(max(mapped,1e-6),1/2.4)-.055);
}
float3 toDisplay(float3 linear) {
    linear=max(0,linear);
    float3 mapped=linear/(1+linear);
    return select(mapped<=.0031308,12.92*mapped,1.055*pow(mapped,1/2.4)-.055);
}
float3 whiteBalance(float3 linear,float temperature) {
    float3 gain=float3(exp2(.3*temperature),1.,exp2(-.35*temperature));
    float luma=dot(gain,float3(.2126,.7152,.0722));
    return linear*(gain/luma);
}
float3 filmicShoulder(float3 linear) {
    float peak=max(linear.r,max(linear.g,linear.b));
    float3 mapped=linear*shoulderGain(peak);
    float white=max(mapped.r,max(mapped.g,mapped.b));
    return lerp(mapped,float3(white),highlightFade(peak));
}
// As in chromaGain, limit a single scale around the neutral axis. Roll
// off smoothly at the upper boundary instead of clipping the peak.
float3 luminanceShoulder(float3 c,float4 tone,float headroom) {
    float peak=max(c.r,max(c.g,c.b));
    float low=min(c.r,min(c.g,c.b));
    float y=dot(c,float3(.2126,.7152,.0722));
    float target=shoulderValue(y,peak,tone.z,headroom);
    float desired=min(tone.w*target/max(y,1e-12),target/max(y-low,1e-12));
    float limit=(headroom-target)/max(peak-y,1e-12);
    return clamp(target+(c-y)*shoulderChroma(desired,limit),0.,headroom);
}
float3 toFinishedDisplay(float3 linear,float4 tone) {
    float3 c=max(0,linear);
    if(tone.y!=0.) c=whiteBalance(c,tone.y);
    if(tone.x>1.5) return linearToSrgb(luminanceShoulder(c,tone,1.));
    float3 mapped=tone.x>.5 ? filmicShoulder(c) : c/(1.+c);
    if(tone.z!=1. || tone.w!=1.) {
        float y=saturate(dot(mapped,float3(.2126,.7152,.0722)));
        float target=contrastLuma(y,tone.z);
        float lo=min(mapped.r,min(mapped.g,mapped.b));
        float hi=max(mapped.r,max(mapped.g,mapped.b));
        mapped=target+(mapped-y)*chromaGain(y,target,lo,hi,tone.w);
    }
    return linearToSrgb(mapped);
}
// Display-linear output of the output pass: 1 is paper white, the curve approaches
// the headroom. Headroom 1 gives the same mapping as toFinishedDisplay before encoding.
float3 toOutputDisplay(float3 linear,float4 tone,float headroom) {
    float3 c=max(0,linear);
    if(tone.y!=0.) c=whiteBalance(c,tone.y);
    if(tone.x>1.5) return luminanceShoulder(c,tone,headroom);
    float3 mapped=saturate(tone.x>.5 ? filmicShoulder(c) : c/(1.+c));
    mapped*=outputLift(max(mapped.r,max(mapped.g,mapped.b)),headroom);
    if(tone.z!=1. || tone.w!=1.) {
        float y=clamp(dot(mapped,float3(.2126,.7152,.0722)),0.,headroom);
        float target=y<1. ? contrastLuma(y,tone.z) : y;
        float lo=min(mapped.r,min(mapped.g,mapped.b));
        float hi=max(mapped.r,max(mapped.g,mapped.b));
        // chromaGain with the ceiling at the headroom instead of 1.
        float gain=min(tone.w*(target/max(y,1e-12)),min(target/max(y-lo,1e-12),(headroom-target)/max(hi-y,1e-12)));
        mapped=target+(mapped-y)*gain;
    }
    return clamp(mapped,0.,headroom);
}
#endif
