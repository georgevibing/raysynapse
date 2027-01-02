// SPDX-License-Identifier: MIT
// One word per pixel. The two signals share 15 bits. Bits 7 and 31 carry
// age, 16..17 the dominant normal axis and 18..30 logarithmic axial depth.
// Only a matching layout and emitter may read these as separate signals.
static const uint PANEL_HISTORY=0x53474336u;
// Surface depth alone cannot separate a moving side from the floor at its foot.
uint panelAxis(float3 n) {
    float3 a=abs(n);
    return a.x>a.y && a.x>a.z ? 0u : (a.y>a.z?1u:2u);
}
float panelDepth(uint packed,float3 n) {
    // Let a normal straddle two axes. The camera supplies an unnormalised
    // cross product, so compare against .35 of its length even at close range.
    uint axis=(packed>>16u)&3u;
    float3 a=abs(n);
    float v=axis==0u?a.x:(axis==1u?a.y:a.z);
    bool supported=axis<3u && v>0. && v*v>=(.35*.35)*dot(n,n);
    return supported ? .25*(exp2(float((packed>>18u)&8191u)*(18./8191.))-1.) : 0.;
}
// In partial shadow, codes 8..119 are the interior steps of a square curve.
// At either end, eight codes describe the same visibility. Use their three
// low bits to resolve small changes in the light that came from other surfaces.
static const uint panelSteps=113u;
float panelVisibility(uint packed) {
    float root=saturate((float(packed&127u)-7.)/float(panelSteps));
    return root*root;
}
uint packPanel(float2 pair,uint age,float depth,float3 n,uint random) {
    // Round with probabilities in linear visibility, even on the square curve.
    float unit=(float(random>>9u)+.5)/8388608.;
    float energy=saturate(pair.x)*float(panelSteps*panelSteps);
    float low=floor(sqrt(energy));
    uint step=uint(low)+uint(unit*(2.*low+1.)<energy-low*low);
    bool endpoint=step==0u || step==panelSteps;
    // Rounding a small update to nearest can freeze a noisy initial estimate.
    float residual=saturate(pair.y)*(endpoint?2047.:255.);
    uint indirect=uint(residual)+uint(float(random&65535u)+.5<frac(residual)*65536.);
    uint vis=step+7u;
    if(endpoint) {
        vis=(vis&120u)|(indirect&7u);
        indirect>>=3u;
    }
    // Half a step is at most .000763 * (depth + .25) metres. Leave
    // zero invalid, including the sky and a missing light point.
    uint z=uint(round(log2(1.+4.*clamp(depth,0.,65504.))*(8191./18.)));
    return vis|((age&1u)<<7u)|((age&2u)<<30u)|(indirect<<8u)|(panelAxis(n)<<16u)|(z<<18u);
}
float encodePanelBounce(float light) {
    // Match the range of the half-float scratch. A ratio saturates too early
    // for bright emitters, especially before exposure.
    return log2(1.+64.*clamp(light,0.,65504.))/22.;
}
float3 panelSignal(uint packed) {
    uint code=packed&127u,q=(packed>>8u)&255u;
    float light=code<8u || code>=120u?float(q*8u+(code&7u))/2047.:float(q)/255.;
    uint age=((packed>>7u)&1u)|((packed>>30u)&2u);
    return float3(panelVisibility(packed),light,float(age)/3.);
}
float decodePanelBounce(float code) {
    return min(65504.,(exp2(22.*saturate(code))-1.)/64.);
}
