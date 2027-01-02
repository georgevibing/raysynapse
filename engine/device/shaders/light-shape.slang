// SPDX-License-Identifier: MIT
// Storage of the light of a probe and its evaluation for a surface, diffuse-grid.slang. tools/light-shape runs this
// file on the CPU against the exact result.
#pragma once
static const float3 fieldGrey=float3(.2126,.7152,.0722);
// A first hit in a fresh probe sweep. The low 20 bits hold the word
// offset from a mesh root (0 miss, 1 retrace, 2 box), then 11 shape bits
// and one bit for the sun. A partial walk cannot certify even a miss.
static const uint fieldMiss=65535u;
uint fieldHitOffset(uint shape,uint offset,bool incomplete) {
    if(incomplete || offset>=1048576u || (shape!=fieldMiss && shape>=2048u)) return 1u;
    return offset;
}
uint fieldHitPack(uint shape,uint offset,bool sunlit) {
    return offset|((shape&2047u)<<20u)|(sunlit?0x80000000u:0u);
}
uint fieldHitWord(uint record) { return record&1048575u; }
uint fieldHitShape(uint record) { return (record>>20u)&2047u; }
bool fieldHitSun(uint record) { return (record&0x80000000u)!=0u; }
// Triangle winding already accounts for mirroring (bit 0). A two-sided
// sheet blocks the ray from either side without enclosing the probe.
bool fieldBack(uint flags,float3 d,inout float3 normal) {
    if(dot(normal,d)>0.) {
        if((flags&2u)==0u) return true;
        normal=-normal;
    }
    return false;
}
// Test the segment from a receiver towards a narrow opening, in units of the probe spacing.
// Reach half a cell diagonal. Count a hit plane only if the two ends lie on opposite sides
// and the receiver sees its front. Soften both tests for the 8-bit octahedral normal and
// half distance. Normal error matters more as the hit moves away from the receiver.
static const float fieldSkyReach=.70710678;
float fieldSkyCrossing(float3 hit,float3 normal,float range,float3 direction,float margin=0.) {
    float side=-dot(hit,normal),facing=-dot(normal,direction)-margin;
    float uncertainty=max(1.e-5,.02*dot(abs(hit),1.)+.001*range);
    return smoothstep(0.,uncertainty,side)*smoothstep(0.,uncertainty,fieldSkyReach*facing-side);
}
// The mean squared distance from a unit sky ray to the normalized
// mean direction is 2 - 2 * |first moment| / open fraction.
float fieldSkySpread(float size,float mean) {
    return sqrt(max(0.,2.-2.*size/max(mean,1.e-6)));
}
// A narrow patch of sky can straddle the horizon even though its centre is
// above the receiver. Limit the extra test to that rim, on the two coarser
// grids. On the finer grids the depth planes already reach the local detail.
float fieldSkyRim(float tilt,float width,float narrow,float reach,float spacing) {
    float confidence=smoothstep(.5,.7,narrow)*smoothstep(0.,.25,tilt);
    confidence*=1.-smoothstep(.5*width,width+.0001,tilt);
    return confidence*smoothstep(2.*spacing,4.*spacing,reach);
}
// The axis of the opening is only one ray. Keep some light even on a hit.
float fieldRimTransmission(float confidence,float relativeDistance) {
    return 1.-.875*confidence*(1.-smoothstep(.25,.5,relativeDistance));
}
// A probe can see a small skylight high above the horizon while a ceiling
// hides it from the receiver. Only test narrow openings on the last grid.
// The tilt ranges are disjoint so the extra walk never extends a rim ray.
float fieldAperture(float tilt,float width,float mean,float narrow,float reach,float spacing) {
    float confidence=smoothstep(.5,.7,narrow)*smoothstep(0.,.25,tilt);
    confidence*=smoothstep(width+.0001,width+.125,tilt);
    confidence*=1.-smoothstep(1./128.,1./64.,mean);
    return confidence*smoothstep(4.*spacing,6.*spacing,reach);
}
// Excess of linear interpolation above a blend in square-root space.
// Both inputs are weighted sums. Leave the result unnormalised so it
// receives the same level weight as the sky moments. Equal probes and
// a single contributing probe have zero excess.
float fieldSkyExcess(float sum,float roots,float weights) {
    return max(0.,sum-roots*roots/max(weights,1.e-9));
}
// A jittered sample can leave a convex ridge when both axes cross
// a discontinuity. Use the geometric mean of their depth spreads
// and of that spread with the projected curvature. A plane and a
// mixed quad on just one axis retain their previous support.
float fieldRidgeSupport(float crest,float span,float2 mixed) {
    float fold=sqrt(mixed.x*mixed.y);
    return saturate(1.-sqrt(max(crest,0.)*fold)/max(span,1.e-9));
}
// Fade from the distance to the corner of a face to half a cell diagonal.
static const float fieldSkyCorner=.8660254;
float fieldApertureTransmission(float confidence,float relativeDistance,float mean) {
    // A probe represents 256 directions. For a uniform position in a
    // cell the expected sum of squared trilinear weights is (2/3)^3.
    // Approximate the chance of observing the opening at least once
    // with a Poisson model. Correlated probes make this a heuristic.
    const float directions=256.*1.5*1.5*1.5;
    float support=1.-exp(-directions*mean);
    return 1.-confidence*support*(1.-smoothstep(fieldSkyReach,fieldSkyCorner,relativeDistance));
}
// After a solar power increase the first few updated directions need not
// represent the whole reflection. Ramp back in once a majority is fresh.
float fieldReflectionTrust(uint flags) {
    return 1.-smoothstep(0.,4.,float((flags>>8u)&15u));
}
// The view sees a surface short of the sample by gap, and above the
// receiving plane by height. Reject a distant foreground or the plane itself.
float fieldScreenBlocker(float gap,float height,float bias,float reach,float stepFraction) {
    float mask=smoothstep(bias,bias+.04*reach,gap)*(1.-smoothstep(.1*reach,.25*reach,gap));
    mask*=smoothstep(bias,bias+.05*reach,height);
    return mask*(1.-smoothstep(.25,.625,stepFraction));
}
float fieldSkyTransmission(float crossing,float narrow) {
    // Discount isolated taps near an edge. A broad sky has no single opening to test.
    return 1.-smoothstep(.25,.75,narrow)*saturate(crossing*crossing);
}
// A fold seen edge on can hide the receiver even when its tangent plane misses.
// Trust a hit in the first quarter of the segment, fading to zero by halfway.
// Exclude the receiver's own plane and hits that may have moved since capture.
float fieldNearHit(float depth,float reach,float height,bool moving) {
    float close=1.-smoothstep(.25*reach,.5*reach+.00001,depth);
    return moving?0.:close*smoothstep(0.,.25*reach+.01,height);
}
float fieldThrough(float nearby,float agreement) {
    // At an edge require more than three quarters of the bilinear footprint.
    return 1.-smoothstep(.75,1.,nearby)*smoothstep(0.,1.,agreement);
}
// Reuse the same support interval for the second look and for coarse refill.
float fieldRefill(float weight) {
    return 1.-smoothstep(.04,.16,weight);
}
// Light of a place that no probe sees, as in a gap narrower than their spacing: a share of the light around it. In a
// slot of 0.5 m between tall blocks a wall receives 4 to 12% of the light outside from 1 m in.
static const float fieldUnseen=.1;
// Fade uncertain light once, even when several levels see the same wall.
// The last level has no coarser donor to screen. Keep its ordinary fallback.
float fieldRemaining(float through,float weights,float blocked,float fade,bool more) {
    float mask=more?fade*fieldRefill(weights)*smoothstep(.002,.03,blocked)*blocked/max(weights+blocked,1.e-9):0.;
    return min(through,lerp(1.,fieldUnseen,mask));
}
// Keep the distance and the vote together. A far hit at the edge of a
// footprint must not dilute the depth of the blockers.
float2 fieldBlocker(float w,float depth,float reach,float crossing) {
    float radius=.01+.2*depth;
    float vote=w*smoothstep(radius,2.*radius,crossing)*(1.-smoothstep(.25*reach,.5*reach+.00001,depth));
    return float2(vote,vote*depth);
}
// Require most of the footprint to cross an obstruction. The closer the
// sampled depths are to the receiver, the less certain the obstruction.
float fieldCrossing(float blocked,float depth,float reach) {
    return 1.-smoothstep(.75,1.,blocked)*saturate(1.-depth/max(blocked*reach,.0001));
}
// Approximate Chiang et al., Taming the Shadow Terminator, eqs. 1 and 2,
// with integrated reflected light instead of a single incident direction.
// A normal map cannot turn a light behind the face into a bright highlight.
float3 fieldHorizon(float3 face,float3 mapped,float cosine) {
    float3 g=saturate(face/max(1.e-8,mapped*cosine));
    return mapped*(g*(1.+g-g*g));
}
// Fit one inverse range to the directional part of reflected light. Both
// slopes use the same solid angles. Only the second weights each return by
// spacing / hypot(spacing, distance). A nearby uniform glow has zero slope.
float fieldRangeFit(float3 slope,float3 nearSlope,float mean) {
    return saturate(dot(slope,nearSlope)/max(dot(slope,slope),max(1.e-16,1.e-6*mean*mean)));
}
// A sampled emitter has its own direction. Fade out the single-lobe fit
// before its contribution reaches a sixteenth of the total.
float fieldRangeWeight(float fit,float lamps) {
    return fit*(1.-smoothstep(0.,.0625,lamps));
}
// Moving away from a finite patch reduces its solid angle. Never amplify
// light or remove more than half on the evidence of a single direction.
float fieldRangeGain(float3 toProbe,float3 slope,float mean,float fit,float concentration) {
    float3 g=slope/max(mean,1.e-6);
    float gg=dot(g,g),along=dot(toProbe,g);
    // Squared travel across the axis. Lose confidence as the mean direction vanishes.
    float side2=max(0.,dot(toProbe,toProbe)*gg-along*along)/max(.0625,gg);
    float axis=max(0.,1.+fit*along);
    // Match a uniform cone with the same second moment K = (c + c*c)/2.
    // Its source disk has radius (distance / spacing) * tan(angle) in cells.
    // Use at most one cell of its area. A broad floor is no point source.
    float c=.5*(sqrt(1.+8.*saturate(concentration))-1.);
    float k=fit*fit,cs=c*c;
    float patch=saturate(k*cs/max(1.e-6,(1.-k)*(1.-cs)));
    // Fade from a hemisphere to a 60 degree half-angle cone.
    float ratio=axis*axis+side2*k*patch*smoothstep(0.,.375,concentration);
    return rcp(clamp(ratio,1.,2.));
}
// Second moments of the directions of a light: the products of a direction with itself and with its next axis.
struct FieldMoments {
    float3 squares,mixed;
    [mutating] void add(float3 d,float power) {
        squares+=power*d*d;
        mixed+=power*d*d.yzx;
    }
    // Concentration of the light around the direction of its slope, from 1 for a single ray through 0 for uniform light
    // to -.5 for a ring around it. Light from two opposite sides has no main direction. It fades there, because the
    // direction would be unstable.
    float narrow(float mean,float3 slope) {
        float size=length(slope);
        float3 axis=slope/max(size,1.e-9);
        float along=dot(squares,axis*axis)+2.*dot(mixed,axis*axis.yzx);
        return clamp((1.5*along-.5*dot(squares,1.))/max(mean,1.e-7),-.5,1.)*saturate(10.*size/max(mean,1.e-7));
    }
};
// Data of a probe beside a mean and three slopes, which cannot distinguish an open sky from a lamp in a grey room: the
// concentration of all light, of the light without the direct light of emitters and of the open sky, then the emitters'
// share of all light. A byte each.
uint fieldShapePack(float3 narrow,float lamps) {
    uint4 code=uint4(saturate(float4((narrow+.5)/1.5,lamps))*255.+.5);
    return code.x|(code.y<<8u)|(code.z<<16u)|(code.w<<24u);
}
float4 fieldShape(uint word) {
    float4 code=float4(uint4(word,word>>8u,word>>16u,word>>24u)&255u)/255.;
    return float4(code.xyz*1.5-.5,code.w);
}
// Irradiance over pi from a mean, three slopes and that shape: the first three bands of a light that is symmetric
// around its main direction, exact for uniform light and for half a sky. A lamp nearby has another direction at the
// probe than at the surface. Its share uses a wider lobe with the same mean and slope, which reduces that error.
float4 fieldBend(float4 mean,float4 x,float4 y,float4 z,float4 narrow,float lamps,float3 n) {
    float4 slope=sqrt(x*x+y*y+z*z);
    float4 along=clamp((x*n.x+y*n.y+z*n.z)/max(slope,1.e-9),-1.,1.);
    float4 light=max(mean+2.*min(slope,.98*mean)*along+mean*narrow*(1.875*along*along-.625),0.);
    [branch] if(lamps>0.) {
        float3 strength=min(slope.rgb/max(mean.rgb,1.e-6),.98);
        float3 power=1.+2.*strength,even=(1.-strength)/(1.+strength);
        float3 wide=mean.rgb*(even+(1.-even)*(power+1.)*pow(max(.5+.5*along.rgb,1.e-4),power));
        light.rgb=lerp(light.rgb,wide,lamps);
    }
    return light;
}
