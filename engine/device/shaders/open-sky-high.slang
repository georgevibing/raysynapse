// The thin high and middle clouds of Quality::openSky: what the passes that make their maps and the passes that draw
// them share. Include open-sky.slang first. See docs/open-sky.md.
// Each cloud is a layer with a height and a small thickness. A ray crosses it once, takes a few places inside and
// adds up what stands there, so near clouds shift against each other and far ones close up as real ones do.
#ifndef OPEN_SKY_HIGH
#define OPEN_SKY_HIGH
static const float HIGH_TILE=48.;   // Kilometres after which the map of the ice repeats.
static const float HIGH_WIDE=384.;  // Kilometres after which everything repeats. Drifts wrap here.
static const float HIGH_CELLS=16.;  // Kilometres after which the map of cells repeats, at a size of 0.5 km.
static const float HIGH_MOST=3.;    // Optical depth of the brightest value in the map of the ice.
static const int HIGH_SHEETS=4;     // Parts of the ice layer, one above the other, in the channels of its map.

struct HighFrame {
    float4 ice;       // Height of its top, thickness (km), optical depth of its thick places, share of the sky it covers.
    float4 iceLook;   // Length of its trails (km), tufts and patches, share of regular crystals, optical depth of the even veil.
    float4 iceWind;   // xz drift (km), then the unit direction in which its trails stretch away from where ice forms.
    float4 middle;    // As ice, for the layer of droplets below it.
    float4 middleLook;// Size of its cells (km), rows of waves, unused, optical depth of the even veil.
    float4 middleWind;
    float4 bake;      // Corner of the part of a map that is made now (texels), its size, seconds.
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

// What the air does to a layer, by direction: small pictures of 96 x 48, four for each layer.
//   0 light of the sun on the layer that reaches the camera    1 light from the sky and the ground around the layer, the same
//   2 light of the air in front of it without 3                3 light of the haze in front of it, still without its phase
// The first three hold more in alpha: how high the sun stands over the layer there, share of light that crosses the air.
static const float2 HIGH_AIR=float2(96,48);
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
// Light that ice sends to an angle, for each unit of its full optical depth. Fitted within 10 percent to a mixture of
// real crystal shapes. 0.6 of what ice scatters stays within a degree and a half, so it counts as light that went on.
static const float ICE_STAYS=.6;
float phaseIce(float c) { return .0843*lobe(c,.943)+.289*lobe(c,.631)+.0296*lobe(c,-.569)+.03*lobe(c,.99); }

// Droplets of 20 micrometres, for half of what they scatter. The other half goes on within two degrees.
float phaseDrops(float c) {
    float g=.5938, k=1.+g*g-2.*g*c;
    return (1.-g*g)/(4.*SKY_PI*k*sqrt(k))*(1.+27.1*c*c)/(1.+27.1*(1.+2.*g*g)/3.)+.12*lobe(c,.97);
}

struct HighSeen {
    float3 light; // Of the layer and of the air in front of it that it makes visible. Exposed.
    float left;   // Share of the light behind it that comes through, for what is smooth like the sky.
    float sharp;  // The same for a small disc like the sun.
    float far;    // Kilometres.
};
HighSeen highNothing() { HighSeen s; s.light=0; s.left=1.; s.sharp=1.; s.far=1e6; return s; }

// Light of the sun that a layer spreads by scattering it more than once, for each unit of light on a face across the sun.
// thick: optical depth straight down. toSun: cosine of the sun to the layer. face: the same to the side of a lump.
// same: the camera sees the side that the sun shines on. It never returns more than came in.
float highSpread(float thick,float toSun,float face,bool same) {
    float x=.5*thick/max(.12,toSun), often=1.-(1.+x)*exp(-x), back=.08*thick/(1.+.08*thick);
    return face/SKY_PI*(same ? back : 1.-back)*often;
}
// Light that was scattered once. seen, lit: optical depths along the ray and toward the sun.
float highOnce(float seen,float lit,bool same) {
    if(same) return seen*(1.-exp(-seen-lit))/max(1e-4,seen+lit);
    float d=lit-seen;
    return seen*(abs(d)<.01 ? exp(-seen) : (exp(-seen)-exp(-lit))/d);
}

#ifdef HIGH_READ
// Reads the layers along a ray. The program declares `high`, `highAir`, `fibres`, `cells`, `around` and `wrap`.
float2 highTurned(float2 p,float2 along) { return float2(p.x*along.x+p.y*along.y,-p.x*along.y+p.y*along.x); }

float2 highPlace2(float h,float3 d,float far) { return sky.eye.xz*.001+d.xz*far; }
// Share of what the map shows that is there, by the cover that the weather asks for.
float highShare(float value,float cover) { return cover<=0. ? 0. : smoothstep(1.-cover-.22,1.-cover+.22,lerp(value,1.,saturate(cover*5.-4.))); }

// The ice. `pixel`: angle of a pixel in radians.
HighSeen highIce(float3 d,float pixel) {
    HighSeen s=highNothing();
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01), top=high.ice.x, middle=top-.5*high.ice.y;
    float far=highReach(h,d.y,middle);
    if(far<0. || (high.ice.z*high.ice.w<=0. && high.iceLook.w<=0.)) return s;
    float mu=skyTilt(h,d.y,far,middle), slope=max(.02,abs(mu));
    float2 place=sky.eye.xz*.001-high.iceWind.xy;
    float foot=far*pixel/sqrt(slope);
    float4 there=wide.SampleLevel(wrap,(place+d.xz*far)/HIGH_WIDE,log2(max(1.,foot*(512./HIGH_WIDE))));
    float share=highShare(there.r,high.ice.w), thick=0.;
    if(share>0.) {
        float level=log2(max(1.,foot*(2048./HIGH_TILE)));
        [unroll] for(int i=0;i<HIGH_SHEETS;++i) {
            float t=far+(.5*high.ice.y-high.ice.y*(i+.5)/HIGH_SHEETS)/slope*sign(mu);
            float v=fibres.SampleLevel(wrap,(place+d.xz*t)/HIGH_TILE,level)[i];
            thick+=v*v;
        }
        thick*=share*high.ice.z*HIGH_MOST;
    }
    // The even veil thins out over hundreds of kilometres and is a little thicker where the trails are.
    thick+=high.iceLook.w*(.55+.9*there.r)*(.9+.15*min(2.,thick));
    float deep=thick/slope;
    float2 uv=highPlace(d,h,middle);
    float4 sun=highAirRead(highAir,around,uv,0), all=highAirRead(highAir,around,uv,1), air=highAirRead(highAir,around,uv,2);
    float4 dust=highAirRead(highAir,around,uv,3);
    float c=dot(d,sky.sun.xyz);
    s.left=exp(-deep*(1.-ICE_STAYS)); s.sharp=exp(-deep);
    // Between trails the sun shines under and through the layer, so a low sun meets less of it than its angle says.
    float toSun=abs(sun.a), k=deep*(1.-ICE_STAYS), lit=thick*(1.-ICE_STAYS)/sqrt(toSun*toSun+.02);
    bool same=sun.a*mu<0.;
    s.light=sun.rgb*(phaseIce(c)/(1.-ICE_STAYS)*highOnce(k,lit,same)+highSpread(thick,toSun,max(.1,toSun),same))+(1.-s.left)*(all.rgb+air.rgb+dust.rgb*phaseHaze(c,sky.hazeLoss.w));
    s.far=far;
    return s;
}

// Half the thickness of the middle layer at a place of its map, as a share of the most. Where a field of clouds ends its
// lumps are smaller.
float highLump(float4 cells,float share) {
    float edge=saturate(1.6-2.*share), v=lerp(lerp(cells.r,cells.a*.8,edge),lerp(cells.g,cells.g*(.4+cells.a),edge),high.middleLook.y);
    v=max(0.,v-.42*(1.-share));
    return v*2.3/(1.+1.3*v); // Never flat on top, or a lump would have no shade.
}
// The middle layer: lumps of droplets in cells and rows, or an even grey veil.
HighSeen highMiddle(float3 d,float pixel) {
    HighSeen s=highNothing();
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01), deepness=high.middle.y, middle=high.middle.x-.5*deepness;
    float far=highReach(h,d.y,middle);
    if(far<0. || (high.middle.z*high.middle.w<=0. && high.middleLook.w<=0.)) return s;
    float mu=skyTilt(h,d.y,far,middle), slope=max(.03,abs(mu)), foot=far*pixel/sqrt(slope);
    float2 place=sky.eye.xz*.001-high.middleWind.xy;
    float4 there=wide.SampleLevel(wrap,(place+d.xz*far)/HIGH_WIDE+.37,log2(max(1.,foot*(512./HIGH_WIDE))));
    float share=highShare(there.g,high.middle.w), veil=high.middleLook.w*(.6+.8*there.g);
    if(share<=0. && veil<=0.) return s;
    float2 uv=highPlace(d,h,middle);
    float4 sun=highAirRead(highAir,around,uv,0), all=highAirRead(highAir,around,uv,1), air=highAirRead(highAir,around,uv,2);
    float4 dust=highAirRead(highAir,around,uv,3);
    float c=dot(d,sky.sun.xyz), toSun=max(.05,abs(sun.a)), up=sun.a>=0. ? 1. : -1.;
    float deep=veil/slope, whole=veil, face=toSun;
    if(share>0.) {
        const int steps=5;
        // A low ray passes many lumps. The nearest hide the rest, so it looks no farther than two of them.
        float cell=high.middleLook.x, scale=HIGH_CELLS*cell/.5, through=min(deepness/slope,2.2*cell);
        float2 at=highTurned(place+d.xz*far+(there.ba-.5)*3.*cell,high.middleWind.zw)/scale;
        float2 along=highTurned(d.xz,high.middleWind.zw)/scale*(.5*through);
        float level=log2(max(1.,(foot+.55*through/steps)*(1024./scale)));
        // The finest detail is the same for all of the ray. Repeated at each step it would draw stripes.
        float fine=cells.SampleLevel(wrap,at,log2(max(1.,foot*(1024./scale)))).b;
        float most=0., sum=0.;
        [unroll] for(int i=0;i<steps;++i) {
            float k=(i+.5)/steps*2.-1., y=mu>0. ? k : -k;  // -1 at the bottom of the layer, 1 at its top.
            float own=highLump(cells.SampleLevel(wrap,at+along*k,level),share);
            own=saturate(own-(1.-own)*(.8*fine-.14));      // Eats the rims and leaves the middle whole.
            // Flatter below and rounder above, with soft edges wider than a step.
            float here=own*own*smoothstep(-.42,.42,(y>0. ? own : .8*own)-abs(y));
            sum+=here; most=max(most,own);
        }
        deep+=2.6*high.middle.z/slope*sum/steps; whole+=high.middle.z*most*most;
        // The side of the lump that is turned to the sun, by how much thicker the layer is a little closer to it.
        float reach=min(.6*deepness/toSun,.4*cell);
        float other=highLump(cells.SampleLevel(wrap,at+highTurned(normalize(sky.sun.xz+1e-5),high.middleWind.zw)*(reach/scale),level+.5),share);
        float lean=(most-saturate(other-(1.-other)*(.8*fine-.14)))*.9*deepness/reach;
        face=clamp((toSun+lean)/sqrt(1.+lean*lean),.02,1.);
    }
    bool same=sun.a*mu<0.;
    float k=.5*deep, gone=1.-exp(-k);
    s.left=1.-gone; s.sharp=exp(-deep); s.far=far;
    s.light=sun.rgb*(phaseDrops(c)*highOnce(k,.5*whole/max(.12,face),same)+gone*highSpread(whole,toSun,face,same))
        +gone*(all.rgb+air.rgb+dust.rgb*phaseHaze(c,sky.hazeLoss.w));
    return s;
}
// All layers that lie behind one another along a ray.
HighSeen highSeen(float3 d,float pixel) {
    HighSeen a=highMiddle(d,pixel), b=highIce(d,pixel);
    if(b.far<a.far) { HighSeen c=a; a=b; b=c; }
    a.light+=a.left*b.light; a.left*=b.left; a.sharp*=b.sharp;
    return a;
}
#endif
#endif
