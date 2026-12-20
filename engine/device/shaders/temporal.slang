// SPDX-License-Identifier: MIT
// Shared photometric raster resolve. UVs are top-left, previous minus current,
// without jitter. The scene occupies the top-left rectangle of the attachments.
// History is always on the unjittered output grid. One bit (the sign of axial
// depth) remembers a thin sample. Zero always means invalid, including blends.
// Other consumers of unsigned history depth cannot reserve this permutation.

float4 surfaceAt(int2 p) {
#ifdef FOUR_SAMPLES
    float4 nearest=motion.Load(p,0);
    // A blend over clear has no opaque depth. The colour alpha distinguishes
    // it from an untouched coverage sample at a partially covered edge.
    bool blended=nearest.z==0 && (nearest.w>0 || sceneColor.Load(p,0).a>0);
    bool replaced=nearest.z<0;
    [unroll] for(int k=1;k<4;++k) {
        float4 tap=motion.Load(p,k);
        blended=blended || (tap.z==0 && (tap.w>0 || sceneColor.Load(p,k).a>0));
        replaced=replaced || tap.z<0;
        // Keep the frontmost covered sample. Do not mix two velocities.
        if(tap.w>0 && (nearest.w<=0 || tap.w<nearest.w)) nearest=tap;
    }
    if(blended || replaced) nearest.xyz=float3(0.,0.,blended ? 0. : -1.);
    return nearest;
#else
    return motion.Load(int3(p,0));
#endif
}

// Is the centre an extremum between two similar sides? A step edge cannot
// acquire the same permission to keep old colour across a depth change.
bool ridge(float a,float b,float c) {
    float gap=min(abs(b-a),abs(b-c));
    return (a-b)*(c-b)>0 && gap>max(abs(a-c),.1*max(a,max(b,c)));
}

struct Reconstruction {
    float3 color;
    float depth;
    float weight;
};

Reconstruction reconstruct(float2 outPixel,int2 home,float3 centre,float4 mv) {
    float2 size=frame.reserved[2].zw;
    float2 uv=outPixel/size;
    float2 samplePoint=(uv+frame.jitter.xy)*frame.screen.xy;
    float2 offset=samplePoint-(float2(home)+.5);
    int2 last=int2(frame.screen.xy)-1;
    float3 mean=0,second=0,lo=1e10,hi=-1e10;
    float3 filtered=0;
    float total=0;
    float4 sides=0;
    float4 front=mv;
    float backDepth=mv.z;
    float spread=0;
    bool mixed=false;
    // The spatial reconstruction, clipping statistics and correspondence
    // test all use the same neighbourhood. Give the closest sample most weight.
    [unroll] for(int i=0;i<9;++i) {
        int2 d=int2(i%3-1,i/3-1);
        int2 p=clamp(home+d,0,last);
        float3 rgb=i==4 ? centre : bloomPixel(p);
        float3 c=yCoCg(rgb);
        if(i==1) sides.x=c.x;
        if(i==3) sides.y=c.x;
        if(i==5) sides.z=c.x;
        if(i==7) sides.w=c.x;
        mean+=c;
        second+=c*c;
        lo=min(lo,c);
        hi=max(hi,c);
        float2 dist=abs(float2(d)-offset);
        float2 kernel=saturate(1.-dist*dist);
        float w=kernel.x*kernel.y;
        filtered+=rgb*w;
        total+=w;
        float4 s=surfaceAt(p);
        if(s.w>0) {
            mixed=mixed || s.z<=0;
            spread=max(spread,length((s.xy-mv.xy)*size));
            if(s.w<front.w) front=s;
            backDepth=max(backDepth,s.z);
        }
    }
    float3 spatial=filtered/max(1e-5,total);
    float y=yCoCg(centre).x;
    bool thin=ridge(sides.x,y,sides.w) || ridge(sides.y,y,sides.z);
    bool coherent=spread<.25 && !mixed;
    bool valid=mv.w>0 && mv.z>0;
    Reconstruction result;
    result.color=spatial;
    // A replacement can seed the next frame, blended samples cannot.
    result.depth=mv.z!=0 && mv.w>0 ? (thin && coherent ? -mv.w : mv.w) : 0.;
    result.weight=0.;
    // Mixed surfaces may share camera motion. Never transport a foreground
    // velocity onto a differently moving background or across a respawn.
    float2 travel=coherent ? front.xy : mv.xy;
    float2 oldUV=uv+travel;
    if(!valid || frame.temporal.x<=0 || any(oldUV<0) || any(oldUV>=1)) return result;

    float2 at=oldUV*size-.5;
    int2 start=int2(floor(at));
    float2 phase=frac(at);
    float3 sum=0;
    float support=0,locked=0;
    [unroll] for(int k=0;k<4;++k) {
        int2 d=int2(k%2,k/2);
        int2 p=clamp(start+d,0,int2(size)-1);
        float4 tap=previous.Load(int3(p,0));
        float2 kernel=1.-abs(float2(d)-phase);
        float w=kernel.x*kernel.y;
        float distance=abs(tap.w);
        float tolerance=max(.005,.015*mv.z);
        bool match=abs(distance-mv.z)<tolerance;
        // A stripe newly revealed on a wall cannot admit a departed
        // occluder. Require a matching front or back surface in this frame.
        bool nearFront=abs(distance-front.z)<max(.005,.015*front.z);
        bool nearBack=abs(distance-backDepth)<max(.005,.015*backDepth);
        bool bridge=coherent && ((thin && nearBack) || (tap.w<0 && nearFront));
        if(distance>0 && (match || bridge)) {
            sum+=tap.rgb*w;
            support+=w;
            if(coherent && tap.w<0) locked+=w;
        }
    }
    if(support<.001) return result;
    float3 old=sum/support;
#ifdef LINEAR_OUTPUT
    old*=abs(frame.temporal.w);
#endif
    float3 history=yCoCg(old);
    mean/=9.;
    float3 span=1.5*sqrt(max(0.,second/9.-mean*mean));
    // Clip towards the box centre, preserving hue on saturated emitters.
    // The lock broadens the box only within observed neighbourhood extrema.
    float lockWeight=saturate(locked/support);
    float3 lower=lerp(max(lo,mean-span),lo,lockWeight);
    float3 upper=lerp(min(hi,mean+span),hi,lockWeight);
    float3 middle=.5*(lower+upper);
    float3 delta=history-middle;
    float3 unit=abs(delta)/max(.5*(upper-lower),1e-6);
    float limit=max(1.,max(unit.x,max(unit.y,unit.z)));
    float3 clipped=max(0.,fromYCoCg(middle+delta/limit));
    // Reject a moving reveal or changing emissive signal more quickly than
    // subpixel jitter. Current samples closest to the output centre earn
    // higher weight when upscaling.
    float disagreement=abs(history.x-y)/max(.001,max(y,history.x));
    float reactive=saturate(disagreement*max(1.-1./limit,saturate(spread)*(1.-lockWeight)));
    float trust=frame.temporal.x*min(1.,2.*support)*(1.-reactive);
    float area=(frame.screen.x*frame.screen.y)/(size.x*size.y);
    float current=lerp(max(.05,1.-4.*dot(offset,offset)),1.,area);
    result.weight=trust/max(.001,trust+(1.-trust)*current);
    result.color=lerp(spatial,clipped,result.weight);
    return result;
}
