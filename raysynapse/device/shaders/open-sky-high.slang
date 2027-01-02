// The thin high and middle clouds of Quality::openSky: declarations shared by the passes that make their maps and the
// passes that draw them. Include open-sky.slang first. See docs/open-sky.md.
// Each cloud is a layer with a height and a small thickness. A ray crosses it once and integrates a few samples inside,
// which gives parallax for near clouds and the right density for far ones.
#ifndef OPEN_SKY_HIGH
#define OPEN_SKY_HIGH
static const float HIGH_TILE=48.;   // Kilometres after which the map of the ice repeats.
static const float HIGH_WIDE=384.;  // Kilometres after which everything repeats. Drifts wrap here.
static const float HIGH_CELLS=16.;  // Kilometres after which the map of cells repeats, at a size of 0.5 km.
static const float HIGH_MOST=3.;    // Optical depth of the brightest value in the map of the ice.
static const int HIGH_SHEETS=4;     // Parts of the ice layer, one above the other, in the channels of its map.

static const float HIGH_LINES=4.;   // Maximum number of aircraft trails.

struct HighFrame {
    float4 ice;       // Height of its top, thickness (km), optical depth of its thick places, share of the sky it covers.
    float4 iceLook;   // Length of its trails (km), tufts and patches, share of regular crystals, optical depth of the even veil.
    float4 iceWind;   // xz drift (km), then the unit direction in which its trails stretch away from where ice forms.
    float4 middle;    // As ice, for the layer of droplets below it.
    float4 middleLook;// Size of its cells (km), rows of waves, radius of its droplets (micrometres), optical depth of the even veil.
    float4 middleWind;
    float4 change;    // Drift of the large-scale cover relative to the clouds (km): xz for the ice, for the middle.
    float4 sheetsX;   // Offset of each of the four sheets of ice (km), which changes the form of the trails.
    float4 sheetsZ;
    float4 body;      // Toward the sun, or toward the moon when the sun no longer reaches the layers. w: 1 for the sun.
    float4 power;     // Its light above the air. w: degrees of azimuth from it to its parhelia, negative without.
    Rows<8> lines;    // Trails of aircraft, two each: xz of the new and of the old end (km); half width (km) at both, optical depth at both.
    float4 bake;      // Corner of the part of a map that is made now (texels), its size, seed.
};

// Kilometres along a ray from height h to the shell at height `top`. Negative where the ray misses it or meets the
// ground first.
float highReach(float h,float mu,float top) {
    float r=sky.ground.w, b=(r+h)*mu, c=(top-h)*(2.*r+top+h), d=b*b+c;
    if(d<0.) return -1.;
    float s=sqrt(d);
    if(c>=0.) return skyGround(h,mu)>0. ? -1. : (b>0. ? c/(b+s) : s-b);
    return b<0. ? c/(b-s) : -1.; // From above it.
}

// Effect of the air on a layer, by direction: small pictures of 64 x 40, four for each layer.
//   0 light of high.body on the layer that reaches the camera  1 light from the sky and the ground around the layer, the same
//   2 light of the air in front of it without 3                3 light of the haze in front of it from the sun, without its phase
// Alpha of 0: how high the body stands over the layer there, as a cosine.
static const float2 HIGH_AIR=float2(64,40);
// Rows run from the horizon of the layer to the zenith, or to the nadir from above.
float2 highPlace(float3 d,float h,float top) {
    float r=sky.ground.w, low=skyHorizon(h), v;
    if(top>=h) v=sqrt(saturate((d.y-low)/(1.-low)));
    else { float q=(r+top)/(r+h), edge=-sqrt(max(0.,1.-q*q)); v=sqrt(saturate((edge-d.y)/(1.+edge))); }
    return float2(atan2(d.z,d.x)/(2.*SKY_PI)+.5,v);
}
float3 highRay(float2 uv,float h,float top) {
    float r=sky.ground.w, low=skyHorizon(h), y;
    if(top>=h) y=low+uv.y*uv.y*(1.-low);
    else { float q=(r+top)/(r+h), edge=-sqrt(max(0.,1.-q*q)); y=edge-uv.y*uv.y*(1.+edge); }
    float a=(uv.x-.5)*2.*SKY_PI, s=sqrt(max(0.,1.-y*y));
    return float3(s*cos(a),y,s*sin(a));
}
float4 highAirRead(Texture2D<float4> air,SamplerState around,float2 uv,int tile) {
    return air.SampleLevel(around,float2(uv.x,(tile*HIGH_AIR.y+.5+uv.y*(HIGH_AIR.y-1.))/(8.*HIGH_AIR.y)),0);
}

float lobe(float c,float g) { float k=1.+g*g-2.*g*c; return (1.-g*g)/(4.*SKY_PI*k*sqrt(k)); }
// Phase function of ice, for each unit of its full optical depth. Fitted within 10 percent to a mixture of real crystal
// shapes. 0.6 of the scattered light stays within 1.5 degrees and counts as transmitted.
static const float ICE_STAYS=.6;
float phaseIce(float c) { return .0843*lobe(c,.943)+.289*lobe(c,.631)+.0296*lobe(c,-.569)+.03*lobe(c,.99); }

// Phase function of droplets for half of what they scatter. The other half is the narrow diffraction peak and counts as
// transmitted.
float phaseWater(float c) {
    float g=.5938, k=1.+g*g-2.*g*c;
    return (1.-g*g)/(4.*SKY_PI*k*sqrt(k))*(1.+27.1*c*c)/(1.+27.1*(1.+2.*g*g)/3.);
}

// The rings and bows of render::skyOptics, 512 angles x 5 rows.
float3 opticsRow(Texture2D<float4> optics,SamplerState smooth,int row,float u) {
    return optics.SampleLevel(smooth,float2((saturate(u)*511.+.5)/512.,(row+.5)/5.),0).rgb;
}
float degreesBetween(float c) { return acos(clamp(c,-1.,1.))*(180./SKY_PI); }
// Phase function of raindrops as a camera sees it. c: cosine between the ray and the sun. Fitted to rays through
// spheres of water: half of the light stays within 26 degrees, and hardly any goes to the side. The bows stand opposite
// the sun with the dark band between them, and the sky inside them is slightly brighter.
float3 phaseRain(Texture2D<float4> optics,SamplerState smooth,float c) {
    float3 p=float3(1.3*exp(-6.36*pow(max(0.,1.-c),.8))+.0018);
    [branch] if(c<-.5) {
        float a=degreesBetween(-c); float3 bow=opticsRow(optics,smooth,0,(a-30.)/30.)*smoothstep(60.,57.,a)*lerp(.31,1.,smoothstep(16.,34.,a));
        if(sky.optics.y!=1.) bow*=sky.optics.y; // SkyLook::rainbow.
        p+=bow;
    }
    return p;
}
// Droplets of a radius in micrometres: corona near the sun, bow and glory opposite to it.
float3 phaseDrops(Texture2D<float4> optics,SamplerState smooth,float c,float radius) {
    float3 p=float3(phaseWater(c)), plain=p;
    [branch] if(c>.93) { // Rings of small droplets are wide and faint.
        float k=max(1.,radius)*.1, a=degreesBetween(c)*k;
        if(a<20.) p+=k*k*max(-.8*p/(k*k),opticsRow(optics,smooth,2,sqrt(a/20.))-phaseWater(cos(a*SKY_PI/180.)))*smoothstep(20.,12.,a);
    } else [branch] if(c<-.5) {
        float a=degreesBetween(-c);
        p=lerp(opticsRow(optics,smooth,1,sqrt(a/60.)),p,smoothstep(50.,60.,a));
    }
    if(sky.optics.x!=1.) p=max(.2*plain,plain+sky.optics.x*(p-plain)); // SkyLook::halo.
    return p;
}
// Brightness of ice with regular crystals at an angle, relative to crushed ice. `body`: toward the light. `dogs`:
// degrees of azimuth to its parhelia. `share`: 0 crushed ice, .25 a faint halo, 1 the strongest display.
float3 crystals(Texture2D<float4> optics,SamplerState smooth,float3 d,float3 body,float dogs,float share) {
    float a=degreesBetween(dot(d,body)); float3 more=0;
    if(a>18. && a<48.) more=opticsRow(optics,smooth,3,(a-18.)/30.)*smoothstep(48.,40.,a);
    float up=(asin(clamp(d.y,-1.,1.))-asin(clamp(body.y,-1.,1.)))*(180./SKY_PI);
    [branch] if(dogs>0. && abs(up)<5.) { // Horizontally oriented plates, within about a degree.
        float round=degreesBetween(dot(normalize(d.xz+1e-6),normalize(body.xz+1e-6)))-dogs;
        more+=5.*opticsRow(optics,smooth,4,(round+2.)/20.)*smoothstep(18.,12.,round)*exp(-.5*up*up/1.2)*smoothstep(48.,30.,dogs);
    }
    if(sky.optics.x!=1.) more*=sky.optics.x; // SkyLook::halo.
    return 1.+share*more;
}

// Kilometres to the nearest layer that a ray can meet, or 1e6. Nearer surfaces hide them.
float highNearest(HighFrame high,float3 d,float h) {
    float a=highReach(h,d.y,high.ice.x-.5*high.ice.y), b=highReach(h,d.y,high.middle.x-.5*high.middle.y);
    return min(a<0. ? 1e6 : a,b<0. ? 1e6 : b);
}

struct HighSeen {
    float3 light; // Of the layer and of the air in front of it that it makes visible. Exposed.
    float left;   // Transmittance for a smooth background like the sky.
    float sharp;  // The same for a small disc like the sun.
    float far;    // Kilometres.
};
HighSeen highNothing() { HighSeen s; s.light=0; s.left=1.; s.sharp=1.; s.far=1e6; return s; }

// Multiply scattered sunlight of a layer, for each unit of light on a face across the sun. thick: optical depth
// straight down. toSun: cosine of the sun to the layer. face: the same to the side of a lump. same: the camera sees the
// sunlit side. The two sides together never return more than the incident light.
float highSpread(float thick,float toSun,float face,bool same) {
    float x=.5*thick/max(.12,toSun), often=1.-(1.+x)*exp(-x), back=.113*thick/(1.+.113*thick);
    return face/SKY_PI*(same ? back : 1.-back)*often;
}
// Single scattering. seen, lit: optical depths along the ray and toward the sun.
float highOnce(float seen,float lit,bool same) {
    if(same) return seen*(1.-exp(-seen-lit))/max(1e-4,seen+lit);
    float d=lit-seen;
    return seen*(abs(d)<.01 ? exp(-seen) : (exp(-seen)-exp(-lit))/d);
}

#ifdef HIGH_READ
// Reads the layers along a ray. The program declares `high`, `highAir`, `fibres`, `cells`, `wide`, `optics`, `smooth` and
// `wrap`.
struct HighRay {
    float3 d;    // Unit direction.
    float2 from; // xz of where it starts, kilometres.
    float h;     // Kilometres above the sea.
    float pixel; // Angle of a pixel in radians.
};
HighRay highEye(float3 d,float pixel) {
    HighRay r; r.d=d; r.from=sky.eye.xz*.001; r.h=clamp(sky.eye.w,.0005,sky.shell.x-.01); r.pixel=pixel; return r;
}
float2 highTurned(float2 p,float2 along) { return float2(p.x*along.x+p.y*along.y,-p.x*along.y+p.y*along.x); }
// Cover of a place, from the value of the map and the cover of the weather.
float highShare(float value,float cover) { return cover<=0. ? 0. : smoothstep(1.-cover-.22,1.-cover+.22,lerp(value,1.,saturate(cover*5.-4.))); }

// A layer as a ray meets it.
struct HighIce { float far, slope, mu, thick; };
// Optical depth of aircraft trails, straight down. A new one is a pair of thin lines that merge. It then widens, breaks
// into beads and thins out.
float highLines(float2 p,float foot) {
    float sum=0.;
    [loop] for(int i=0;i<int(HIGH_LINES);++i) {
        float4 ends=high.lines[2*i], look=high.lines[2*i+1];
        if(look.z<=0. && look.w<=0.) continue;
        float2 v=ends.zw-ends.xy; float size=max(1e-3,length(v)), q=dot(p-ends.xy,v)/(size*size);
        if(q<0. || q>1.) continue;
        float across=dot(p-ends.xy,float2(-v.y,v.x))/size, half=lerp(look.x,look.y,q);
        if(abs(across)>4.*half+foot) continue;
        float along=q*size;
        float4 rough=cells.SampleLevel(wrap,float2(along,across)/float2(9.,5.)+.13*i,log2(max(1.,foot*(1024./5.))));
        float old=saturate(q*3.);
        across+=(rough.b-.5)*half*1.6*old;
        float wide=max(half,.7*foot), x=across/wide;
        float body=exp(-.5*x*x)*half/wide*(1.+old*(1.8*rough.a*rough.a-.6));
        sum+=lerp(look.z,look.w,q)*max(0.,body)*smoothstep(0.,.02,q)*smoothstep(1.,.75,q);
    }
    return sum;
}
HighIce highIceAt(HighRay r) {
    HighIce o; o.thick=0.; o.slope=1.; o.mu=1.;
    float middle=high.ice.x-.5*high.ice.y;
    o.far=high.ice.z*high.ice.w<=0. && high.iceLook.w<=0. && high.lines[1].z<=0. ? -1. : highReach(r.h,r.d.y,middle);
    if(o.far<0.) return o;
    o.mu=skyTilt(r.h,r.d.y,o.far,middle); o.slope=max(.02,abs(o.mu));
    float2 place=r.from-high.iceWind.xy;
    float foot=o.far*r.pixel/sqrt(o.slope);
    float there=wide.SampleLevel(wrap,(place-high.change.xy+r.d.xz*o.far)/HIGH_WIDE,log2(max(1.,foot*(512./HIGH_WIDE)))).r;
    float share=highShare(there,high.ice.w);
    [branch] if(share>0.) {
        float2 size; fibres.GetDimensions(size.x,size.y);
        float level=log2(max(1.,foot*(size.x/HIGH_TILE)));
        [unroll] for(int i=0;i<HIGH_SHEETS;++i) {
            float t=o.far+(.5*high.ice.y-high.ice.y*(i+.5)/HIGH_SHEETS)/o.slope*sign(o.mu);
            float2 uv=(place+r.d.xz*t+float2(high.sheetsX[i],high.sheetsZ[i]))/HIGH_TILE;
#ifdef WEB
            float v=fibres.SampleLevel(wrap,uv,level)[i];
#else
            // Keep the same two footprints as the other backends. A fractional D3D12 sample can weight them differently.
            float lower=floor(level);
            float v=lerp(fibres.SampleLevel(wrap,uv,lower)[i],fibres.SampleLevel(wrap,uv,lower+1.)[i],level-lower);
#endif
            o.thick+=v*v;
        }
        o.thick*=share*high.ice.z*HIGH_MOST;
    }
    // The even veil varies over hundreds of kilometres and is slightly thicker near the trails.
    o.thick+=high.iceLook.w*(.55+.9*there)*(.9+.15*min(2.,o.thick));
    o.thick+=highLines(r.from+r.d.xz*o.far,foot);
    return o;
}
// Light of the air around a layer: `all` reaches it from every side, `front` is between it and the eye.
struct HighLit { float4 sun; float3 all, front; };
HighLit highLit(HighRay r,float middle,int first) {
    HighLit l; float2 uv=highPlace(r.d,r.h,middle);
    l.sun=highAirRead(highAir,wrap,uv,first);
    l.all=highAirRead(highAir,wrap,uv,first+1).rgb;
    [branch] if(any(sky.cloudColor.rgb!=1.)) l.sun.rgb*=sky.cloudColor.rgb; // SkyLook::cloudColor and cloudShade, as in low clouds.
    [branch] if(any(sky.cloudShade.rgb!=1.)) l.all*=sky.cloudShade.rgb;
    l.front=highAirRead(highAir,wrap,uv,first+2).rgb+highAirRead(highAir,wrap,uv,first+3).rgb*phaseHaze(dot(r.d,sky.sun.xyz));
    return l;
}
HighSeen highIce(HighRay r) {
    HighSeen s=highNothing();
    HighIce o=highIceAt(r);
    if(o.far<0. || o.thick<=1e-5) return s;
    float deep=o.thick/o.slope, c=dot(r.d,high.body.xyz);
    s.left=exp(-deep*(1.-ICE_STAYS)); s.sharp=exp(-deep); s.far=o.far;
    HighLit l=highLit(r,high.ice.x-.5*high.ice.y,0);
    // The sun also reaches the layer through gaps between trails, so the path of a low sun is shorter than its angle
    // gives.
    float toSun=abs(l.sun.a), k=deep*(1.-ICE_STAYS), lit=o.thick*(1.-ICE_STAYS)/sqrt(toSun*toSun+.02);
    bool same=l.sun.a*o.mu<0.;
    float3 phase=phaseIce(c)/(1.-ICE_STAYS)*crystals(optics,smooth,r.d,high.body.xyz,high.power.w,high.iceLook.z);
    s.light=l.sun.rgb*(phase*highOnce(k,lit,same)+highSpread(o.thick,toSun,max(.1,toSun),same))+(1.-s.left)*(l.all+l.front);
    return s;
}

// Half the thickness of the middle layer at a place of its map, as a share of the largest. Lumps are smaller at the
// border of a field.
float highLump(float4 cells,float share) {
    float edge=saturate(1.6-2.*share), v=lerp(lerp(cells.r,cells.a*.8,edge),lerp(cells.g,cells.g*(.4+cells.a),edge),high.middleLook.y);
    v=max(0.,v-.42*(1.-share));
    return v*2.3/(1.+1.3*v); // Never flat on top, because a flat lump has no shading.
}
// The middle layer: lumps of droplets in cells and rows, or an even grey veil. deep: optical depth along the ray, whole:
// straight down, lean: how steeply the lump rises toward the sun.
struct HighDrops { float far, slope, mu, deep, whole, lean; };
HighDrops highMiddleAt(HighRay r) {
    HighDrops o; o.slope=1.; o.mu=1.; o.deep=0.; o.whole=0.; o.lean=0.;
    float deepness=high.middle.y, middle=high.middle.x-.5*deepness;
    o.far=high.middle.z*high.middle.w<=0. && high.middleLook.w<=0. ? -1. : highReach(r.h,r.d.y,middle);
    if(o.far<0.) return o;
    o.mu=skyTilt(r.h,r.d.y,o.far,middle); o.slope=max(.03,abs(o.mu));
    float across=o.far*r.pixel, foot=across/sqrt(o.slope); float2 place=r.from-high.middleWind.xy;
    float4 there=wide.SampleLevel(wrap,(place-high.change.zw+r.d.xz*o.far)/HIGH_WIDE+.37,log2(max(1.,2.*across*(512./HIGH_WIDE))));
    // Within a field, patches of a few kilometres are denser, thicker and greyer than others. They keep the texture of
    // far clouds, where single lumps are smaller than a pixel, and vary the border of the field.
    float2 patch=wide.SampleLevel(wrap,(place-high.change.zw+r.d.xz*o.far)/(.25*HIGH_WIDE)+.71,log2(max(1.,2.*across*(2048./HIGH_WIDE)))).rg-.5;
    float share=highShare(there.g+.34*patch.g,high.middle.w), full=high.middle.z*exp2(2.6*patch.r+1.6*(there.b-.5));
    o.whole=high.middleLook.w*(.6+.8*there.g); o.deep=o.whole/o.slope;
    [branch] if(share>0.) {
        const int steps=5;
        float2 size; cells.GetDimensions(size.x,size.y);
        // A low ray passes many lumps. The nearest occlude the rest, so the march covers no more than two of them.
        float cell=high.middleLook.x, scale=HIGH_CELLS*cell/.5, through=min(deepness/o.slope,2.2*cell);
        float2 at=highTurned(place+r.d.xz*o.far+(there.ba-.5)*3.*cell,high.middleWind.zw)/scale;
        float2 along=highTurned(r.d.xz,high.middleWind.zw)/scale*(.5*through);
        float level=log2(max(1.,(foot+.9*through/steps)*(size.x/scale)));
        // The finest detail is constant along the ray. Repeated at each step it would show as stripes.
        float fine=.8*cells.SampleLevel(wrap,at,log2(max(1.,foot*(size.x/scale)))).b-.14;
        float most=0., sum=0., weights=1e-6;
        [unroll] for(int i=0;i<steps;++i) {
            float k=(i+.5)/steps*2.-1., y=o.mu>0. ? k : -k; // -1 at the bottom of the layer, 1 at its top.
            float own=highLump(cells.SampleLevel(wrap,at+along*k,level),share);
            own=saturate(own-(1.-own)*fine);                // Erodes the rims and keeps the middle.
            // Flatter below and rounder above, with soft edges wider than a step.
            float here=own*own*own*smoothstep(-.42,.42,(y>0. ? own : .8*own)-abs(y));
            sum+=here;
            // A weighted mean close to the largest value. The largest value alone would leave a ridge for each step.
            float w=own*own*own*own; most+=w*own; weights+=w;
        }
        most/=weights;
        float lumps=full*most*most; o.deep+=3.*full/o.slope*sum/steps; o.whole+=lumps;
        // Slope of the lump toward the sun, from the change of thickness at a place closer to it.
        [branch] if(sum>0.) {
            float reach=min(.6*deepness/max(.05,abs(high.body.y)),.4*cell);
            float other=highLump(cells.SampleLevel(wrap,at+highTurned(normalize(high.body.xz+1e-5),high.middleWind.zw)*(reach/scale),level+.5),share);
            // An even sheet between the lumps has no slope, so the slope is scaled by the share of the lumps.
            o.lean=(most-saturate(other-(1.-other)*fine))*.9*deepness/reach*lumps/max(1e-4,o.whole);
        }
    }
    return o;
}
HighSeen highMiddle(HighRay r) {
    HighSeen s=highNothing();
    HighDrops o=highMiddleAt(r);
    if(o.far<0. || o.deep<=1e-4) return s;
    HighLit l=highLit(r,high.middle.x-.5*high.middle.y,4);
    float c=dot(r.d,high.body.xyz), toSun=max(.05,abs(l.sun.a)), face=clamp((toSun+o.lean)/sqrt(1.+o.lean*o.lean),.02,1.);
    // SkyLook::cloudContrast: how far the sides of a lump differ from an even sheet.
    [branch] if(sky.cloudColor.w!=1.) face=clamp(toSun*pow(face/toSun,sky.cloudColor.w),.02,1.);
    bool same=l.sun.a*o.mu<0.;
    float k=.5*o.deep, gone=1.-exp(-k);
    s.left=1.-gone; s.sharp=exp(-o.deep); s.far=o.far;
    s.light=l.sun.rgb*(phaseDrops(optics,smooth,c,high.middleLook.z)*highOnce(k,.5*o.whole/max(.12,face),same)+gone*highSpread(o.whole,toSun,face,same))
        +gone*(l.all+l.front);
    return s;
}
// All layers that lie behind one another along a ray.
HighSeen highSeen(HighRay r) {
    HighSeen a=highMiddle(r), b=highIce(r);
    if(b.far<a.far) { HighSeen c=a; a=b; b=c; }
    a.light+=a.left*b.light; a.left*=b.left; a.sharp*=b.sharp;
    return a;
}
// Transmittance of the layers toward the sun or moon at a place on the ground: xz and height in kilometres, and the
// width of the footprint. Light in the narrow forward peak of ice and droplets counts as transmitted.
float highShade(float2 place,float height,float width) {
    HighRay r; r.d=high.body.xyz; r.from=place; r.h=max(height,.0005); r.pixel=0.;
    if(r.d.y<=.01) return 1.; // The light is at or below the horizon.
    float far=(max(high.ice.x,high.middle.x)-r.h)/r.d.y; r.pixel=width/max(1.,far);
    HighIce a=highIceAt(r); HighDrops b=highMiddleAt(r);
    return exp(-(a.far<0. ? 0. : a.thick/a.slope*(1.-ICE_STAYS))-(b.far<0. ? 0. : .5*b.deep));
}
#endif

// The picture of the layers, light and transmittance, has half the size of the view. Read it in the sky with
// uv=(pixel-sky.jitter.xy)/size of the view. Sharper than a bilinear read and clamped to the neighbourhood. `used`:
// texels of the picture that belong to the view. The rest is from a larger one.
float4 highRead(Texture2D<float4> picture,SamplerState smooth,float2 uv,float2 used) {
    float2 size; picture.GetDimensions(size.x,size.y);
    if(size.x<=1.) return 0.; // There are no high clouds.
    float2 p=clamp(uv*used,.5,used-.5), i=floor(p-.5)+.5, f=p-i;
    float2 a=f*(-.5+f*(1.-.5*f)), b=1.+f*f*(-2.5+1.5*f), c=f*(.5+f*(2.-1.5*f)), e=f*f*(-.5+.5*f), m=b+c;
    float2 at=clamp(i+c/m,.5,used-.5)/size, low=max(i-1.,.5)/size, top=min(i+2.,used-.5)/size;
    float4 v=picture.SampleLevel(smooth,at,0), sum=v*(m.x*m.y); float all=m.x*m.y;
    sum+=picture.SampleLevel(smooth,float2(low.x,at.y),0)*(a.x*m.y); all+=a.x*m.y;
    sum+=picture.SampleLevel(smooth,float2(top.x,at.y),0)*(e.x*m.y); all+=e.x*m.y;
    sum+=picture.SampleLevel(smooth,float2(at.x,low.y),0)*(m.x*a.y); all+=m.x*a.y;
    sum+=picture.SampleLevel(smooth,float2(at.x,top.y),0)*(m.x*e.y); all+=m.x*e.y;
    v=max(0.,sum/all);
    return float4(v.rgb,min(1.,v.a));
}
// Transmittance for the disc of the sun or moon and for stars, which a cloud blurs long before it hides the sky.
float highSharp(float left) { return pow(left,2.3); }
#endif
