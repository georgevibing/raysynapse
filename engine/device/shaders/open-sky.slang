// Quality::openSky: what every pass of the living sky shares. See docs/open-sky.md.
// Lengths are kilometres in here and metres in the scene. Y points up. All light is linear: illuminance and
// radiance in the units of Lighting::radiance, not exposed.
// Its three channels are not red, green and blue. Air, haze, clouds and the tables work with light at 610, 540 and
// 450 nm, because three wavelengths and a matrix give the colours of a whole spectrum, and red, green and blue do not:
// they turn dusk purple. skyColour() makes the colours of the scene from it, once, where light leaves the sky.
// Mirrors gpu::detail::SkyFrame in engine/device/open-sky.hpp.
#ifndef OPEN_SKY
#define OPEN_SKY
#include "rows.slang"
struct SkyFrame {
    float4 eye;       // Place of the camera in metres. w: its height above the sea in kilometres.
    float4 forward;   // Unit. w: 1 for a parallel view.
    float4 right, up; // Times the half extent of the picture at one unit of depth.
    float4 previousEye, previousForward, previousRight, previousUp; // previousEye.w: 1 if they are valid.
    float4 screen;    // Width and height of the view in pixels, then their inverses.
    float4 jitter;    // Subpixel shift of this frame in pixels, then that of the last one.
    float4 clock;     // Seconds, seconds since the last frame, number of the frame, exposure of the scene.
    float4 sun;       // Unit direction toward the sun as it is seen. w: radius of its disc in radians.
    float4 sunLight;  // Illuminance above the air. 1, 1, 1 has the colour of the sun. w: how much brighter its disc is.
    float4 moon;      // As sun.
    float4 moonLight; // Illuminance above the air. w: lit share of its disc.
    float4 molecules; // Scattering at the sea, per kilometre. w: kilometres of air as dense as at the sea, 8.515 on earth.
    float4 haze;      // Scattering at the sea, per kilometre. w: scale height.
    float4 hazeLoss;  // Extinction at the sea, per kilometre. w: how strongly it scatters forward, the mean cosine.
    float4 ozone;     // Absorption at its densest, per kilometre. w: height of that place.
    float4 ground;    // Share of light that the ground returns. w: radius of the planet.
    float4 shell;     // Thickness of the air, half the thickness of the ozone, kilometres of the distance grid, unused.
    float4 stars[3];  // Rows that turn a direction to that of the star map. w: light of a star of magnitude 0, radiance
                      // of the glow of the night overhead, radiance of the brightest parts of the milky way.
    float4 droplets;  // How haze scatters: forwardness of its wide lobe and of its narrow one, how much the narrow one
                      // scatters back, its share. See phaseHaze.
    float4 layers;    // Kilometres where the haze ends, 1/depth of that edge, haze in the free air above as a share of
                      // that at the sea, scattering of the thin dust 20 km up per kilometre.
    float4 colour[3]; // Rows from light at the three wavelengths to the colours of the scene. w of the first: see skyInside.
    float4 work;      // Strip of the milky way that is drawn, first row of repeated scattering that is due, how many.
    // The taste of a game, render::SkyLook. Neutral values change no bit. All colours in here scale light at the three
    // wavelengths, before skyColour.
    float4 own[3];     // As colour, for what keeps its colour at night: discs, stars, lightning. See skyOwn. w of the first:
                       // 1 if they differ from colour.
    float4 airTint;    // Scale of the light of the air before surfaces and clouds, less 1. See skyVeil. w: how much of that air counts.
    float4 glow;       // How much more the air shines along the horizon, less 1. See skyBand. Then how much stars flicker.
    float4 cloudColor; // Scale of the light of clouds that comes straight from sun or moon. w: contrast of their shade.
    float4 cloudShade; // Scale of the light of the sky in them. w: brightness of their rim before the sun.
    float4 optics;     // Brightness of rings around sun and moon, of the rainbow.
};
// The programs of the camera have their own constants in the first group, so there the sky has the second.
#ifdef SKY_SECOND
[[vk::binding(0,1)]] ConstantBuffer<SkyFrame> sky : register(b2);
#else
[[vk::binding(0,0)]] ConstantBuffer<SkyFrame> sky : register(b0);
#endif

static const float SKY_PI=3.14159265359;

// Height above the sea at `along` kilometres on a ray that starts at height h with the cosine mu to the zenith.
// Never squares the radius of the planet, so a place centimetres above the ground stays there.
float skyHeight(float h,float mu,float along) {
    float r=sky.ground.w;
    float delta=h*(2.*r+h)+along*(along+2.*(r+h)*mu);
    return delta/(r+sqrt(max(0.,r*r+delta)));
}
// Cosine to the zenith of the same direction at that place.
float skyTilt(float h,float mu,float along,float there) {
    return clamp(((sky.ground.w+h)*mu+along)/(sky.ground.w+there),-1.,1.);
}
// Kilometres from height h to where the air ends.
float skyTop(float h,float mu) {
    float r=sky.ground.w, b=(r+h)*mu;
    return max(0.,sqrt(max(0.,b*b+(sky.shell.x-h)*(2.*r+h+sky.shell.x)))-b);
}
// Kilometres to the ground, or negative where the ray misses it.
float skyGround(float h,float mu) {
    float r=sky.ground.w, b=(r+h)*mu, c=h*(2.*r+h), d=b*b-c;
    return mu<0. && d>=0. ? c/(-b+sqrt(d)) : -1.;
}
// Cosine to the zenith of the horizon.
float skyHorizon(float h) {
    return -sqrt(max(0.,h*(2.*sky.ground.w+h)))/(sky.ground.w+h);
}
struct Air {
    float3 molecules, haze; // Scattering per kilometre.
    float3 loss;            // Extinction per kilometre.
};
// Air by height as a share of that at the sea: the standard atmosphere within 3 percent up to 80 km. One exponential
// holds three times too much air at 40 km, which is where dusk is lit.
float airDensity(float h) {
    h*=8.515/sky.molecules.w;
    return exp(-h*(.07957132+h*(.003909027+h*(-7.667888e-5+h*4.64628e-7))));
}
float hazeDensity(float h) {
    float edge=saturate((sky.layers.x-h)*sky.layers.y+.5);
    return exp(-h/sky.haze.w)*edge*edge*(3.-2.*edge)+sky.layers.z*exp(-.125*h);
}
Air airAt(float h) {
    h=max(0.,h);
    float thin=airDensity(h), dust=hazeDensity(h), high=sky.layers.w*max(0.,1.-abs(h-20.)*.125);
    float layer=max(0.,1.-abs(h-sky.ozone.w)/sky.shell.y);
    Air a;
    a.molecules=sky.molecules.rgb*thin;
    a.haze=sky.haze.rgb*dust+high;
    a.loss=a.molecules+sky.hazeLoss.rgb*dust+high+sky.ozone.rgb*layer;
    return a;
}
float phaseMolecules(float c) { return 3./(16.*SKY_PI)*(1.+c*c); }
// Henyey and Greenstein's. Its share of light by the cosine to the way it came from, for each steradian.
float phaseWide(float c,float g) {
    float k=max(1e-6,1.+g*g-2.*g*c);
    return (1.-g*g)/(4.*SKY_PI*k*sqrt(k));
}
// Haze of real droplets: a wide lobe and the narrow one of Draine that makes the glow around the sun. The CPU works
// out the four numbers from the size of the droplets. Evaluate it at every pixel. No small table can hold it.
float phaseHaze(float c) {
    float4 s=sky.droplets;
    float narrow=phaseWide(c,s.y)*(1.+s.z*c*c)/(1.+s.z*(1.+2.*s.y*s.y)/3.);
    return lerp(phaseWide(c,s.x),narrow,s.w);
}

// The light that is left of a beam from outside the air, by height and direction.
float2 throughPlace(float h,float mu) {
    float r=sky.ground.w, most=sqrt(sky.shell.x*(2.*r+sky.shell.x)), rise=sqrt(max(0.,h*(2.*r+h)));
    float near=sky.shell.x-h, far=rise+most;
    return float2((skyTop(h,mu)-near)/max(1e-6,far-near),rise/most);
}
void throughRay(float2 uv,out float h,out float mu) {
    float r=sky.ground.w, most=sqrt(sky.shell.x*(2.*r+sky.shell.x)), rise=most*uv.y;
    h=sqrt(rise*rise+r*r)-r;
    float near=sky.shell.x-h, far=rise+most, d=near+uv.x*(far-near);
    mu=d<=0. ? 1. : clamp((most*most-rise*rise-d*d)/(2.*(r+h)*d),-1.,1.);
}
float2 insideTexels(float2 uv,float2 size) { return (.5+saturate(uv)*(size-1.))/size; }

float3 skyThrough(Texture2D<float4> through,SamplerState smooth,float h,float mu) {
    return through.SampleLevel(smooth,insideTexels(throughPlace(max(0.,h),mu),float2(256,64)),0).rgb;
}
// The same for the disc of the sun or the moon, which the planet hides bit by bit.
float3 skyBeam(Texture2D<float4> through,SamplerState smooth,float h,float mu,float radius) {
    float low=skyHorizon(max(0.,h));
    float seen=smoothstep(-radius,radius,mu-low);
    return seen>0. ? seen*skyThrough(through,smooth,h,max(mu,low+1e-4)) : float3(0);
}

// The whole sky from one place, SKY_VIEW texels. Finer near the horizon, where it changes most. The upper half of the
// rows shows the sky and the lower half the planet. The horizon itself is the middle of a row in both, and a direction
// reads only its own half, so nothing of the ground leaks into the sky. Above the air the upper half shows no more than
// the thin ring of air around the planet.
static const float2 SKY_VIEW=float2(256,144);
// Angles from the horizon to the nadir and to the top of the picture.
float2 viewSpan(float h) {
    float down=acos(clamp(-skyHorizon(h),-1.,1.)), r=sky.ground.w, over=h-sky.shell.x;
    float top=over>0. ? acos(clamp(-sqrt(max(0.,over*(2.*r+sky.shell.x+h)))/(r+h),-1.,1.)) : 0.;
    return float2(down,SKY_PI-down-top);
}
float2 viewPlace(float3 d,float h) {
    float2 span=viewSpan(h);
    // As asin near the horizon, because a cosine loses small angles.
    float over=SKY_PI-span.x-2.*asin(min(1.,.5*length(d-float3(0,1,0))));
    float rows=.5*SKY_VIEW.y-1.;
    float row=over>=0. ? rows*(1.-sqrt(saturate(over/span.y))) : rows+1.+rows*sqrt(saturate(-over/span.x));
    return float2(atan2(d.z,d.x)/(2.*SKY_PI)+.5,(row+.5)/SKY_VIEW.y);
}
// Middle of a texel. `ground`: the row belongs to the planet.
float3 viewRay(uint2 texel,float h,out bool ground) {
    float2 span=viewSpan(h);
    float rows=.5*SKY_VIEW.y-1.;
    ground=float(texel.y)>rows+.5;
    float k=ground ? (float(texel.y)-rows-1.)/rows : 1.-float(texel.y)/rows;
    float from=SKY_PI-span.x+(ground ? span.x : -span.y)*k*k;
    float around=((texel.x+.5)/SKY_VIEW.x-.5)*2.*SKY_PI;
    return float3(sin(from)*cos(around),cos(from),sin(from)*sin(around));
}
// The haze around the moon has two channels in the tables, at 610 and 450 nm. Between them the air takes light away
// with the fourth power of the wavelength.
float3 viewMoon(float red,float blue) { return float3(red,pow(max(1e-30,red),.735)*pow(max(1e-30,blue),.265),blue); }
// The clear sky without sun, moon and stars, from the tables of csView. As exposed as they are.
float3 skyLight(Texture2D<float4> view,Texture2D<float4> haze,SamplerState around,float3 d,float h) {
    float2 uv=viewPlace(d,h);
    float4 a=view.SampleLevel(around,uv,0), b=haze.SampleLevel(around,uv,0);
    float3 light=a.rgb+b.rgb*phaseHaze(dot(d,sky.sun.xyz));
    if(sky.moonLight.g>0.) light+=viewMoon(a.a,b.a)*phaseHaze(dot(d,sky.moon.xyz));
    return light;
}
// Direction through a pixel, not normalized: its part along `forward` is one. Pixel p of a jittered picture shows
// skyRay(p-sky.jitter.xy). In a parallel view every ray has the same direction and starts at skyStart.
float3 skyRay(float2 pixel) {
    float2 ndc=float2(2.,-2.)*(pixel*sky.screen.zw)+float2(-1.,1.);
    return sky.forward.w>0. ? sky.forward.xyz : sky.forward.xyz+sky.right.xyz*ndc.x+sky.up.xyz*ndc.y;
}
// Where that ray starts, in metres from the camera.
float3 skyStart(float2 pixel) {
    float2 ndc=float2(2.,-2.)*(pixel*sky.screen.zw)+float2(-1.,1.);
    return sky.forward.w>0. ? sky.right.xyz*ndc.x+sky.up.xyz*ndc.y : float3(0);
}
// The whole sky in one square, up in the middle and down at its corners. skyUnfold takes the middle of a texel.
float2 skyFold(float3 d) {
    float2 p=d.xz/(abs(d.x)+abs(d.y)+abs(d.z));
    if(d.y<0.) p=(1.-abs(p.yx))*float2(p.x<0. ? -1. : 1.,p.y<0. ? -1. : 1.);
    return .5*p+.5;
}
float3 skyUnfold(float2 uv) {
    float2 p=2.*uv-1.;
    float3 d=float3(p.x,1.-abs(p.x)-abs(p.y),p.y);
    if(d.y<0.) d.xz=(1.-abs(p.yx))*float2(p.x<0. ? -1. : 1.,p.y<0. ? -1. : 1.);
    return normalize(d);
}
// Keeps a colour inside of what red, green and blue can mix, with its brightness and hue: the reddest light of a sunset
// lies outside. Colours that a game made stronger bend before a channel runs out, or a sunset ends in a flat patch.
float3 skyInside(float3 c) {
    float y=max(0.,dot(c,float3(.2126,.7152,.0722))), low=min(c.x,min(c.y,c.z));
    [branch] if(sky.colour[0].w>0.) {
        float knee=y*sky.colour[0].w;
        return low<knee ? y+(c-y)*((y-knee*(.4+.6*exp((low-knee)/max(1e-30,.6*knee))))/max(1e-30,y-low)) : c;
    }
    return low<0. ? max(0.,y+(c-y)*(y/max(1e-30,y-low))) : c;
}
// Light at the three wavelengths in the colours of the scene. Called once, where light leaves the passes of the sky.
float3 skyColour(float3 light) {
    return skyInside(float3(dot(sky.colour[0].rgb,light),dot(sky.colour[1].rgb,light),dot(sky.colour[2].rgb,light)));
}
// The same for what keeps its colour at night, when the light of the sky takes another.
float3 skyOwn(float3 light) {
    return skyInside(float3(dot(sky.own[0].rgb,light),dot(sky.own[1].rgb,light),dot(sky.own[2].rgb,light)));
}
// SkyLook::horizonGlow for the light of the air along a direction seen from height h, in a band of some ten degrees.
float skyBand(float h,float3 d) {
    float up=7.*(d.y-skyHorizon(h));
    return 1.+sky.glow.x/(1.+up*up);
}
// SkyLook::airTint for the light of the air before a surface or a cloud. `left`: what that air leaves of the light
// behind it. Where next to nothing is left a surface looks like the sky beside it, so there the scale goes away.
float3 skyVeil(float left) {
    float gone=1.-saturate(left);
    return 1.+sky.airTint.rgb*(1.-gone*gone*gone*gone);
}
// What air leaves of the light of a surface, for each colour of the scene. Right for white and grey ones.
float3 skyTint(float3 left) {
    return saturate(skyColour(left)/max(1e-6,skyColour(float3(1))));
}
#endif
