// SPDX-License-Identifier: MIT
// Shared photometric raster resolve. UVs are top-left, previous minus current,
// without jitter. The scene occupies the top-left rectangle of the attachments.
// Axial depth stays positive for all readers. A separate pair follows the
// unjittered output grid and the same write index as the colour history.
[[vk::binding(6,0)]] StructuredBuffer<uint2> priorDetail : register(t5);
[[vk::binding(7,0)]] RWStructuredBuffer<uint2> nextDetail : register(u2);

// The last lane may be a negative depth: colour the rear surface borrowed.
uint2 packDetail(float4 v) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    // A non-ridge may store a negative sky correction instead of a positive surround.
    v=clamp(v,float4(0.,0.,-65000.,-65000.),65000.);
#else
    v=clamp(v,float4(0.,0.,0.,-65000.),65000.);
#endif
    return uint2(f32tof16(v.x)|(f32tof16(v.y)<<16u),f32tof16(v.z)|(f32tof16(v.w)<<16u));
}
float4 unpackDetail(uint2 v) {
    return float4(f16tof32(v.x&65535u),f16tof32(v.x>>16u),f16tof32(v.y&65535u),f16tof32(v.y>>16u));
}
uint detailIndex(int2 p,float2 size) { return uint(p.y)*uint(size.x)+uint(p.x); }

float sceneAlpha(int2 p) {
#ifdef FOUR_SAMPLES
    return max(max(sceneColor.Load(p,0).a,sceneColor.Load(p,1).a),max(sceneColor.Load(p,2).a,sceneColor.Load(p,3).a));
#else
    return sceneColor.Load(int3(p,0)).a;
#endif
}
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

// Two points on the ray of this sample, at rest in the world, at these depths of the previous view. Returns the depth
// of the front one in this view, or zero once the two have moved apart on the screen or the eye has passed it. The rear
// one has to match the motion of the pixel, otherwise the result is zero. Orthographic views are excluded: near and far
// move apart there only while the view turns.
float together(float2 uv,float2 travel,float front,float back) {
    float3 a=float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x);
    float3 b=float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y);
    float3 c=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
    float whole=dot(a,cross(b,c));
    if(whole==0.) return front;
    float2 at=uv+frame.jitter.xy;
    float2 ndc=at*float2(2.,-2.)+float2(-1.,1.);
    // One unit of axial depth in this view. See vsSky.
    float3 ray=(cross(b,c)*ndc.x+cross(c,a)*ndc.y+cross(a,b))/whole;
    float4 turn=frame.previous.apply(float4(ray,0.)),eye=frame.previous.apply(float4(frame.eyeTime.xyz,1.));
    float2 along=(float2(front,back)-eye.w)/turn.w;
    if(turn.w<=0. || along.y<=0.) return front;
    if(along.x<=0.) return 0.;
    float2 rear=projectUV(turn*along.y+eye);
    float2 size=frame.reserved[2].zw;
    bool known=length((rear-at+frame.jitter.zw-travel)*size)<.25;
    return known && length((projectUV(turn*along.x+eye)-rear)*size)>=.25 ? 0. : along.x;
}

static const float BORROWED=32.; // In the first lane, above any count of remaining frames.

struct Reconstruction {
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    float blockedSky;
#endif
    float3 color;
    float depth;
    float weight;
    // Remaining frames, coverage, surrounding light, depth behind a ridge. Without one it is zero, or the
    // negative depth of the ridge whose lock this pixel carries on.
    float4 detail;
    float2 travel;
    float3 lo,hi;
    float2 anchor; // Previous and current depth of the supporting surface.
    float2 outline; // The same of the nearer surface at an outline that moves apart, or zero.
    float nearest; // Its previous depth at an outline that moves with what is behind, or zero.
    bool open; // The outline stands before sky.
    float memory; // The largest share of history at an outline.
#ifdef ATMOSPHERE
    float sky;
#endif
};

#ifdef OPEN_SKY
// Where all pixels around this one are sky and differ by at most 1%, about a step of the display, history is not read:
// it is clamped to their range, so it cannot change more than that. Only a ridge that this frame missed may keep a
// colour outside that range, such as a wire before the sky. Compiled only with the open sky.
static const float SKY_DEPTH=60000.; // As in open-sky-picture.slang.
bool keepsRidge(float2 uv,float2 size) {
    if(frame.temporal.x<=0. || any(uv<0.) || any(uv>=1.)) return false;
    int2 start=int2(floor(uv*size-.5));
    bool found=false;
    [unroll] for(int k=0;k<4;++k) {
        float left=f16tof32(priorDetail[detailIndex(clamp(start+int2(k%2,k/2),0,int2(size)-1),size)].x&65535u);
        found=found || left>1. && left<BORROWED;
    }
    return found;
}
#endif

Reconstruction reconstruct(float2 outPixel,int2 home,float3 centre,float4 mv) {
    float2 size=frame.reserved[2].zw;
    float2 uv=outPixel/size;
    float2 samplePoint=(uv+frame.jitter.xy)*frame.screen.xy;
    float2 offset=samplePoint-(float2(home)+.5);
    int2 last=int2(frame.screen.xy)-1;
    float3 mean=0,second=0,lo=1e10,hi=-1e10;
    float3 filtered=0;
    float total=0;
#ifdef ATMOSPHERE
    float uncovered=0;
#endif
    float4 sides=0;
    float4 front=mv;
    float backDepth=mv.z;
    float backNow=mv.w;
    float spread=0;
    bool mixed=false;
    // Sky has no motion. A planar mirror rejects its own motion, because its picture moves independently. Neither can
    // keep an outline that something else draws on it.
    uint seen=0;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    float removed=0.;
#endif
    float mirrored=0;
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
        removed+=w*max(0.,-sceneColor.Load(int3(p,0)).a);
#endif
#ifdef ATMOSPHERE
        // Use the same spatial footprint for geometry and its missing coverage.
        uncovered+=opticsColor(p).w*w;
#endif
        total+=w;
        float4 s=surfaceAt(p);
        if(s.w>0) {
            // The plane forbids reuse of its own reflection, not a
            // neighbour's foreground surface in front of it.
            mirrored=max(mirrored,s.z==-2. ? s.w : 0.);
            // Two forms of one test. `continue` is slow on Apple GPUs in the browser, and the form without it is slower
            // on Direct3D 12.
#ifdef WEB
            if(s.z!=-2. || mv.z<=0. || before(s.w,mv.w))
#else
            if(s.z==-2. && mv.z>0. && !before(s.w,mv.w)) continue;
#endif
            {
                mixed=mixed || s.z<=0;
                seen|=s.z<=0 && s.z!=-2. ? 2u : 0u;
                spread=max(spread,length((s.xy-mv.xy)*size));
                if(front.w<=0 || s.w<front.w) front=s;
                if(s.z>backDepth) {
                    backDepth=s.z;
                    backNow=s.w;
                }
            }
        }
#ifndef ATMOSPHERE
        // The analytic sky joins after the history, so its share of a pixel is not kept.
        else seen|=sceneAlpha(p)>0. ? 2u : 1u;
#endif
    }
    bool open=(seen&1u)!=0u,veiled=(seen&2u)!=0u;
    float3 spatial=filtered/max(1e-5,total);
#ifdef OPEN_SKY
    [branch] if(min(mv.z,front.w)>=.99*SKY_DEPTH && !mixed && seen==0u && all(hi-lo<=.01*lo.x)) {
        [branch] if(!keepsRidge(uv+mv.xy,size)) {
            Reconstruction sky=(Reconstruction)0;
            sky.color=spatial;
            sky.depth=mv.w;
            sky.lo=lo;
            sky.hi=hi;
            sky.anchor=float2(0.,mv.w); // The finer samples keep their depth, but are not read.
            sky.memory=1.;
            return sky;
        }
    }
#endif
    float y=yCoCg(centre).x;
    bool vertical=ridge(sides.x,y,sides.w);
    bool thin=vertical || ridge(sides.y,y,sides.z);
    float surround=thin ? (vertical ? sides.x+sides.w : sides.y+sides.z)*.5 : y;
    bool coherent=spread<.25 && !mixed;
    bool valid=mv.w>0 && mv.z>0;
    Reconstruction result;
    result.color=spatial;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    bool separateSky=frame.finishBloom.w>=8. && frame.finishBloom.w<12. && mv.z!=-2. && mv.z!=0. && mv.w>0.;
    result.blockedSky=separateSky ? removed/max(1.e-5,total) : 0.;
#endif
#ifdef ATMOSPHERE
    result.sky=uncovered/max(1e-5,total);
#endif
    // A replacement can seed the next frame, blended samples cannot.
    result.depth=mv.z!=0 && mv.w>0 ? mv.w : 0.;
    bool hit=thin && coherent && result.depth>0;
    // A shadow crossing a flat receiver moves independently of its motion
    // vector. Only a separate surface in front of the supporting plane can
    // justify keeping a ridge after the current observation disappears.
    bool separate=backNow-mv.w>=max(.005,.015*mv.w);
    result.detail=float4(hit && separate ? 8. : 0.,hit ? 1. : 0.,surround,hit ? backNow : 0.);
    result.weight=0.;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    if(result.detail.x<=1. && result.blockedSky>0.) result.detail.z=-result.blockedSky;
#endif
    // An outline with parallax to the surface behind it. The samples of one output pixel alternate between its two
    // sides. Follow the nearer surface from either side, so the outline keeps its coverage. Blended and replaced
    // samples have no motion to follow.
    bool stands=front.z>0. && !veiled && (open || before(front.w,mirrored));
    bool contour=valid && !mixed ? !coherent || stands : !valid && stands;
    float2 travel=contour || !mixed && !valid ? front.xy : mv.xy;
    // The outline of a body that turns is not a fixed line on it, so its motion is wrong by about as much as
    // the motion varies there. Keep only as much memory as holds the sum of that error below half a pixel.
    result.memory=1.;
    // On such a body the nearest sample moves faster than the outline, and that error would add up over the
    // history. Follow the sample of the front surface next to this pixel.
    [branch] if(contour || valid && !mixed && before(front.w,backNow)) {
        float2 slowest=front.xy,fastest=front.xy;
        float closest=1e10;
        [unroll] for(int j=0;j<9;++j) {
            int2 d=int2(j%3-1,j/3-1);
            float4 s=surfaceAt(clamp(home+d,0,last));
            if(s.w>0. && s.z!=-2. && !before(front.w,s.w)) {
                slowest=min(slowest,s.xy);
                fastest=max(fastest,s.xy);
                float2 dist=float2(d)-offset;
                float away=dot(dist,dist);
                travel=away<closest ? s.xy : travel;
                closest=min(closest,away);
            }
        }
        if(contour) result.memory=.5/(.5+length((fastest-slowest)*size));
    }
    // Depths apart that move together: an outline at rest, or a floor seen at a low angle.
    // Four samples smooth those within the frame.
#ifdef FOUR_SAMPLES
    bool stair=false;
#else
    bool stair=coherent && valid && !contour && before(front.w,backNow);
#endif
    // What the rear surface takes along the outline comes from elsewhere on it.
    // Mark it, so that surface does not keep the colour once it is uncovered.
    if(contour && (mv.w<=0. || before(front.w,mv.w))) result.detail.x=BORROWED;
    result.travel=travel;
    result.lo=lo;
    result.hi=hi;
    // Two neighbouring scene texels may cover different slats at low
    // resolution. A ridge need not be visible in either texel. Follow
    // the same rear plane for the fine grid only while all motion agrees.
    result.anchor=coherent && valid ? float2(backDepth,backNow) : float2(0.);
    result.outline=contour ? front.zw : float2(0.);
    result.nearest=stair ? front.z : 0.;
    result.open=open;
    if(frame.finishBloom.w>=28.) return result;
    float2 oldUV=uv+travel;
    if(!(valid || contour) || frame.temporal.x<=0 || any(oldUV<0) || any(oldUV>=1)) return result;

    float2 at=oldUV*size-.5;
    int2 start=int2(floor(at));
    float2 phase=frac(at);
    float3 sum=0,least=1e10,most=0;
    float support=0,locked=0;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    float priorSky=0.;
#endif
    float3 carried=0;
    float2 held=0.; // Depth of the ridge that a lock keeps, from the sample that counts most.
    float exposureRatio=1.;
#ifdef LINEAR_OUTPUT
    exposureRatio=abs(frame.temporal.w);
#endif
    // Either side of an outline may have filled this pixel, so only a surface in front of both counts as gone.
    // Elsewhere the depth has to match, over the whole step where one surface spans more than the tolerance.
    bool step=contour || stair;
    float nearest=step ? front.z : mv.z,farthest=contour ? 1e10 : stair ? backDepth : mv.z;
    nearest-=max(.005,.015*nearest);
    farthest+=max(.005,.015*farthest);
    float foreign=contour ? 1e10 : BORROWED;
    float rear=contour ? 0. : result.anchor.x;
    [unroll] for(int k=0;k<4;++k) {
        int2 d=int2(k%2,k/2);
        int2 p=clamp(start+d,0,int2(size)-1);
        float4 tap=previous.Load(int3(p,0));
        float2 kernel=1.-abs(float2(d)-phase);
        float w=kernel.x*kernel.y;
        float distance=tap.w;
        float4 prior=unpackDetail(priorDetail[detailIndex(p,size)]);
        bool match=distance>nearest && distance<farthest;
        // A stripe newly revealed on a wall cannot admit a departed
        // occluder. Require a matching front or back surface in this frame.
        bool nearFront=abs(distance-front.z)<max(.005,.015*front.z);
        bool nearBack=abs(distance-backDepth)<max(.005,.015*backDepth);
        bool observed=prior.y>0. && prior.w>0.;
        bool bridge=coherent && ((thin && nearBack) || (observed && nearFront));
        if(distance>0 ? (match || bridge) && prior.x<foreign : contour && open) {
            sum+=tap.rgb*w;
            least=min(least,tap.rgb);
            most=max(most,tap.rgb);
            support+=w;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
            if(prior.x<=1.) priorSky+=w*max(0.,-prior.z)*exposureRatio;
#endif
            if(coherent && observed) locked+=w;
        }
        // Reproject the lock on the same support as the finer samples. If the
        // ridge disappears, its foreground depth is no longer a match. Its
        // surrounding surface must still match in depth, motion and light.
        float anchor=observed ? prior.w : distance;
        float light=prior.z*exposureRatio;
        if(rear>0. && prior.x>1. && prior.x<BORROWED && abs(anchor-rear)<max(.005,.015*rear)
           && abs(light-surround)<max(.001,.05*surround)) {
            carried+=float3(prior.x-1.,prior.y,1.)*w;
            if(w>held.y) held=float2(observed ? distance : -prior.w,w);
        }
    }
    // A lock follows the surface behind the ridge. It ends when the two move apart.
    bool keeps=carried.z>0.;
    [branch] if(keeps && held.x>0.) {
        held.x=together(uv,travel,held.x,rear);
        keeps=held.x>0.;
    }
    if(keeps) {
        float2 prior=carried.xy/carried.z;
        if(!hit) {
            result.detail.x=prior.x;
            result.detail.w=-held.x;
        }
        result.detail.y=lerp(prior.y,hit ? 1. : 0.,.125);
    }
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    // The ridge lock owns its surround. On moving and unsupported surfaces use only the current estimate.
    if(result.detail.x>1.) result.detail.z=surround;
    else if(separateSky && support>.999 && !contour && !open && max(abs(mv.x)*size.x,abs(mv.y)*size.y)<.125) {
        result.blockedSky=lerp(result.blockedSky,priorSky/support,.9);
        result.detail.z=result.blockedSky>0. ? -result.blockedSky : surround;
    }
#endif
    if(support<.001) return result;
    // Without the finer grid an outline would blur a little with every linear
    // read. Read it with a cubic, held to the range of the four nearest samples.
    // Five filtered samples leave out the corners, which hardly count.
    [branch] if(frame.finishBloom.w<12. && step && support>.99999) {
        float4 wx=catmullWeights(phase.x),wy=catmullWeights(phase.y);
        float2 inner=float2(wx.y+wx.z,wy.y+wy.z),first=float2(start)+.5;
        float2 middle=(first+float2(wx.z,wy.z)/inner)/size,low=(first-1.)/size,high=(first+2.)/size;
        float4 cubic=float4(previous.SampleLevel(linearClamp,middle,0).rgb,1.)*(inner.x*inner.y);
        cubic+=float4(previous.SampleLevel(linearClamp,float2(middle.x,low.y),0).rgb,1.)*(inner.x*wy.x);
        cubic+=float4(previous.SampleLevel(linearClamp,float2(low.x,middle.y),0).rgb,1.)*(wx.x*inner.y);
        cubic+=float4(previous.SampleLevel(linearClamp,float2(high.x,middle.y),0).rgb,1.)*(wx.w*inner.y);
        cubic+=float4(previous.SampleLevel(linearClamp,float2(middle.x,high.y),0).rgb,1.)*(inner.x*wy.w);
        sum=clamp(cubic.rgb/cubic.a,least,most)*support;
    }
    float3 old=sum/support;
#ifdef LINEAR_OUTPUT
    old*=abs(frame.temporal.w);
#endif
    float3 history=yCoCg(old);
    mean/=9.;
    float3 span=1.5*sqrt(max(0.,second/9.-mean*mean));
    // Clip towards the box centre, preserving hue on saturated emitters.
    // Only an observed ridge can extend the clip to the current extrema.
    // The finer grid may retain a decaying lock through a missed observation.
    float lockWeight=saturate(locked/support);
    float3 lower=lerp(max(lo,mean-span),lo,lockWeight);
    float3 upper=lerp(min(hi,mean+span),hi,lockWeight);
    float3 middle=.5*(lower+upper);
    float3 delta=history-middle;
    float3 unit=abs(delta)/max(.5*(upper-lower),1e-6);
    float limit=max(1.,max(unit.x,max(unit.y,unit.z)));
    // A diffuse return can put a very bright emitter inside the box. A
    // small chroma error must not drag valid luminance towards that source.
    float3 corrected=frame.bounce.w<0. ? clamp(history,lower,upper) : middle+delta/limit;
    // Shared history flags 8..11 opt into recovery. A stationary opaque step
    // alternates between two surfaces as the jitter moves. A single sample
    // of one must not clip away the other. Keep normal depth rejection,
    // support, current-sample weighting and the view's memory cap.
    bool fixedStep=frame.finishBloom.w>=8. && frame.finishBloom.w<12. && stair && !open &&
        support>.999 && max(spread,length(travel*size))<.01 && backNow>1.05*front.w &&
        abs(front.w-front.z)<.001*front.w && abs(backNow-backDepth)<.001*backNow;
    if(fixedStep) corrected=history;
    float3 clipped=max(0.,fromYCoCg(corrected));
    // Reject a moving reveal or changing emissive signal more quickly than
    // subpixel jitter. Current samples closest to the output centre earn
    // higher weight when upscaling.
    float disagreement=abs(history.x-y)/max(.001,max(y,history.x));
    // The two sides of an outline alternate between frames. This does not count as a reveal.
    float apart=contour || stair ? 0. : saturate(spread)*(1.-lockWeight);
    float reactive=fixedStep ? 0. : saturate(disagreement*max(1.-1./limit,apart));
    float trust=frame.temporal.x*min(1.,2.*support)*(1.-reactive);
    // There a long memory blurs an outline more than it smooths it.
    if(frame.finishBloom.w<12. && contour) trust*=.6;
    trust=min(trust,result.memory);
    float area=(frame.screen.x*frame.screen.y)/(size.x*size.y);
    float current=lerp(max(.05,1.-4.*dot(offset,offset)),1.,area);
    result.weight=trust/max(.001,trust+(1.-trust)*current);
    result.color=lerp(spatial,clipped,result.weight);
    return result;
}

// The tail of each detail buffer is a true 2W by 2H image. Only the
// fragment for the parent pixel writes its four children. Work in stable
// output space, with separate current-sample distances and reprojection
// footprints for the four positions. The ordinary colour history remains
// at display size for other passes.
// May this pixel take a finer sample that saw a surface at this depth?
bool fits(Reconstruction r,float depth) {
    if(r.outline.x>0.) return depth!=0. ? !before(abs(depth),r.outline.x) : r.open;
    if(r.nearest>0.) return depth>0. && !before(depth,r.nearest) && !before(r.anchor.x,depth);
    return depth>0. && abs(depth-r.anchor.x)<max(.005,.015*r.anchor.x);
}
float3 supersample(Reconstruction r,float2 pixel) {
    float2 size=frame.reserved[2].zw;
    float2 fine=size*2.;
    uint first=uint(size.x)*uint(size.y);
    float3 sum=0.;
    float gain=1.;
#ifdef LINEAR_OUTPUT
    gain=abs(frame.temporal.w);
#endif
    float2 delta=r.travel*fine;
    int2 base=int2(floor(delta));
    float2 fraction=frac(delta);
    bool reusable=frame.temporal.x>0. && (r.anchor.x>0. || r.outline.x>0.);
#if defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN) || defined(RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE)
    // Fold child and tap indices before code generation. A driver hint alone
    // can leave dynamically indexed private arrays in the fragment shader.
#define DETAIL_LOOP [ForceUnroll]
#else
#define DETAIL_LOOP [unroll]
#endif
#if !defined(WEB) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    // The four child centres move together. Their overlapping 4x4 cubic
    // footprints cover a single 5x5 tile. Keep it packed until use. Only
    // WebGPU uses direct reads. Vulkan also defines WEB for other bindings.
    uint2 tile[25];
    // Depth compatibility depends on the parent surface, so all four
    // children can share the same 25 answers, even along a silhouette.
    uint validMask=0u;
    [ForceUnroll] for(int t=0;t<25;++t) tile[t]=uint2(0);
    [branch] if(reusable) {
        [ForceUnroll] for(int t=0;t<25;++t) {
            int2 p=clamp(int2(pixel)*2+base+int2(t%5,t/5)-1,0,int2(fine)-1);
            uint2 packed=priorDetail[first+detailIndex(p,fine)];
            tile[t]=packed;
#ifndef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
            if(fits(r,unpackDetail(packed).w)) validMask|=1u<<t;
#endif
        }
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
        // Every tap uses the same surface test. Select it once per parent.
        [branch] if(r.outline.x>0.) {
            [ForceUnroll] for(int t=0;t<25;++t) {
                float depth=unpackDetail(tile[t]).w;
                bool kept=select(depth!=0.,!before(abs(depth),r.outline.x),r.open);
                validMask|=uint(kept)<<t;
            }
        } else [branch] if(r.nearest>0.) {
            [ForceUnroll] for(int t=0;t<25;++t) {
                float depth=unpackDetail(tile[t]).w;
                bool kept=(depth>0.) & !before(depth,r.nearest) & !before(r.anchor.x,depth);
                validMask|=uint(kept)<<t;
            }
        } else {
            [ForceUnroll] for(int t=0;t<25;++t) {
                float depth=unpackDetail(tile[t]).w;
                bool kept=(depth>0.) & (abs(depth-r.anchor.x)<max(.005,.015*r.anchor.x));
                validMask|=uint(kept)<<t;
            }
        }
#endif
    }
#endif
    DETAIL_LOOP for(int i=0;i<4;++i) {
        int2 sub=int2(pixel)*2+int2(i%2,i/2);
        float2 uv=(float2(sub)+.5)/fine;
        float2 pos=(uv+frame.jitter.xy)*frame.screen.xy;
        int2 point=clamp(int2(floor(pos)),0,int2(frame.screen.xy)-1);
        float3 value=r.color;
        // At an outline each position remembers which of the two surfaces it saw.
        float seen=r.anchor.y;
        [branch] if(r.outline.x>0.) {
            seen=max(0.,surfaceAt(point).w);
            if(before(r.outline.y,seen)) seen=-seen;
        }
        if(reusable && all(uv+r.travel>=0.) && all(uv+r.travel<1.)) {
            float3 history=0.,least=1e10,most=0.;
            float3 inner[4];
            float support=0.;
            DETAIL_LOOP for(int k=0;k<4;++k) {
                int2 step=int2(k%2,k/2);
#if defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
                int2 p=clamp(sub+base+step,0,int2(fine)-1);
                float4 tap=unpackDetail(priorDetail[first+detailIndex(p,fine)]);
                bool compatible=fits(r,tap.w);
#else
                // Bilinear support starts one row and one column in.
                int index=6+i%2+i/2*5+step.x+step.y*5;
                float4 tap=unpackDetail(tile[index]);
                bool compatible=(validMask&(1u<<index))!=0;
#endif
                float2 w=1.-abs(float2(step)-fraction);
                inner[k]=tap.rgb;
                if(compatible) {
                    least=min(least,tap.rgb);
                    most=max(most,tap.rgb);
                    history+=tap.rgb*(w.x*w.y);
                    support+=w.x*w.y;
                }
            }
            // Repeated linear reads blur moving detail. Where the four samples differ, read a cubic held to their
            // range. Flat areas keep the linear result.
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
            // The four 4x4 footprints start at bits 0, 1, 5 and 6 of the row-major 5x5 tile.
            // Only the perimeter needs an extra check. The inner four already determine support.
            uint outer=0x7a52fu<<uint(i%2+5*(i/2));
            [branch] if((validMask&outer)==outer && support>.99999 && any(fraction>0.) && any(most-least>.03*most)) {
#else
            [branch] if(support>.99999 && any(fraction>0.) && any(most-least>.03*most)) {
#endif
                float4 wx=catmullWeights(fraction.x),wy=catmullWeights(fraction.y);
                float3 cubic=0.;
                bool whole=true;
                DETAIL_LOOP for(int k=0;k<16;++k) {
                    int2 step=int2(k%4,k/4);
                    float weight=wx[step.x]*wy[step.y];
                    if(step.x%3!=0 && step.y%3!=0) {
                        cubic+=inner[step.y*2+step.x-3]*weight;
                        continue;
                    }
#if defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
                    int2 p=clamp(sub+base+step-1,0,int2(fine)-1);
                    float4 tap=unpackDetail(priorDetail[first+detailIndex(p,fine)]);
                    whole=whole && fits(r,tap.w);
#else
                    int index=i%2+i/2*5+step.x+step.y*5;
                    float4 tap=unpackDetail(tile[index]);
#ifndef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                    whole=whole && (validMask&(1u<<index))!=0;
#endif
#endif
                    cubic+=tap.rgb*weight;
                }
                if(whole) history=clamp(cubic,least,most)*support;
            }
            if(support>.5) {
                float2 error=pos-(float2(point)+.5);
                float3 old=yCoCg(history*(gain/support));
                // No permission to retain disappeared detail without a
                // surviving observation of the same background light.
                float3 bounded=clamp(old,r.lo,r.hi);
                bool live=r.detail.x>0. && r.detail.y>0.;
                float3 safe=max(0.,fromYCoCg(live ? old : bounded));
                // A jittered texel close to a child centre carries more
                // information than one near its corner. Normalise the
                // parabolic footprint (mean pi/8 on a unit square).
                float observation=saturate(1.-4.*dot(error,error))*2.546479;
#ifdef FOUR_SAMPLES
                // One frame already holds four samples of the outline.
                if(r.outline.x>0.) observation*=4.;
#endif
                float trust=min(frame.temporal.x*support,r.memory);
                float fresh=(1.-trust)*observation;
                value=lerp(safe,bloomPixel(point),fresh/max(1e-5,trust+fresh));
            }
        }
        nextDetail[first+detailIndex(sub,fine)]=packDetail(float4(value,seen));
        sum+=value;
    }
#undef DETAIL_LOOP
    return sum*.25;
}

// The stationary grid visits a different point in each phase. Bin each
// raster sample into exactly one display pixel. Each of the four records
// keeps its own surface key, mean and count. The count divided by the sum
// is that surface's measured area over all phases, including phases when
// the foreground hid a different surface.
float3 integrate(inout Reconstruction r,float2 pixel) {
    float2 size=frame.reserved[2].zw;
    float2 extent=frame.screen.xy;
    float2 lower=(floor(pixel)/size+frame.jitter.xy)*extent;
    float2 upper=lower+extent/size;
    uint parent=detailIndex(int2(pixel),size);
    uint start=uint(size.x)*uint(size.y)+parent*4u;
    uint2 packed=uint2(0);
    uint4 counts=uint4(0);
    uint4 keys=uint4(0);
    float3 means[4];
    float gain=1.;
#ifdef LINEAR_OUTPUT
    gain=abs(frame.temporal.w);
#endif
    bool warm=frame.temporal.x>0.;
    if(warm) packed=priorDetail[parent];
    [unroll] for(int i=0;i<4;++i) {
        counts[i]=(packed[i/2]>>uint((i%2)*16))&65535u;
        uint2 tap=uint2(0);
        if(counts[i]>0u) tap=priorDetail[start+uint(i)];
        keys[i]=tap.y>>16u;
        means[i]=unpackDetail(tap).rgb*gain;
    }
    uint observed=0u;
#ifdef FOUR_SAMPLES
    [unroll] for(int k=0;k<4;++k) {
        float2 offset=k==0 ? float2(3,1) : k==1 ? float2(7,3) : k==2 ? float2(1,5) : float2(5,7);
        offset*=.125;
#else
    {
        float2 offset=float2(.5);
#endif
        int2 p=int2(ceil(lower-offset));
        if(all(p>=0) && all(p<int2(extent)) && all(float2(p)+offset<upper)) {
#ifdef FOUR_SAMPLES
            float4 texel=sceneColor.Load(p,k);
            float4 mv=motion.Load(p,k);
#else
            float4 texel=sceneColor.Load(int3(p,0));
            float4 mv=motion.Load(int3(p,0));
#endif
            if(mv.z!=0. || (mv.w==0. && texel.a==0.)) {
                uint id=mv.w==0. ? 0u : f32tof16(texel.a);
                int slot=0;
                [unroll] for(int j=1;j<4;++j)
                    if(counts[j]<counts[slot]) slot=j;
                [unroll] for(int j=0;j<4;++j)
                    if(counts[j]!=0u && keys[j]==id) slot=j;
                float3 rgb=sceneUnits(texel.rgb);
#ifndef ATMOSPHERE
                if(id==0u) rgb=frame.clear.rgb;
#endif
                if(keys[slot]!=id) {
                    keys[slot]=id;
                    counts[slot]=0u;
                }
                ++counts[slot];
                means[slot]+=(rgb-means[slot])/float(counts[slot]);
                ++observed;
            }
        }
    }
    float3 sum=0.;
    uint total=0u;
    [unroll] for(int i=0;i<4;++i) {
        total+=counts[i];
        sum+=means[i]*float(counts[i]);
        uint2 value=packDetail(float4(means[i],0.));
        value.y|=keys[i]<<16u;
        nextDetail[start+uint(i)]=value;
    }
#ifdef ATMOSPHERE
    if(total>0u) {
        uint empty=0u;
        [unroll] for(int i=0;i<4;++i)
            if(keys[i]==0u) empty+=counts[i];
        r.sky=float(empty)/float(total);
    }
#endif
    if(total>=1024u) counts=(counts+1u)>>1u;
    nextDetail[parent]=uint2(counts.x|(counts.y<<16u),counts.z|(counts.w<<16u));
#ifndef FOUR_SAMPLES
    // Do not feed the transition back into the per-surface means. A
    // stationary pixel at reduced scale can go several phases without
    // receiving a sample. Keep its last display colour in the meantime.
    if(frame.reserved[3].w==-1. && total<4u) {
        float4 prior=previous.Load(int3(int2(pixel),0));
        if(prior.w>0.) {
            r.weight=1.-float(total)*.25;
            return lerp(prior.rgb*gain,sum/max(1.,float(total)),float(total)*.25);
        }
    }
#endif
    if(total==0u) return r.color;
    r.weight=1.-float(observed)/float(total);
    return sum/float(total);
}
