// Quality::openSky: what every pass of the living sky shares. See docs/open-sky.md.
// Lengths are kilometres in here and metres in the scene. Y points up. All light is linear: illuminance and
// radiance in the units of Lighting::radiance, not exposed.
// Mirrors gpu::detail::SkyFrame in engine/device/open-sky.hpp.
#ifndef OPEN_SKY
#define OPEN_SKY
struct SkyFrame {
    float4 eye;       // Place of the camera in metres. w: its height above the sea in kilometres.
    float4 forward;   // Unit. w: 1 for a parallel view.
    float4 right, up; // Times the half extent of the picture at one unit of depth.
    float4 previousEye, previousForward, previousRight, previousUp; // previousEye.w: 1 if they are valid.
    float4 screen;    // Width and height of the view in pixels, then their inverses.
    float4 jitter;    // Subpixel shift of this frame in pixels, then that of the last one.
    float4 clock;     // Seconds, seconds since the last frame, number of the frame, exposure of the scene.
    float4 sun;       // Unit direction toward the sun. w: radius of its disc in radians.
    float4 sunLight;  // Illuminance above the air. w: how much brighter its disc is than the light it gives.
    float4 moon;      // As sun.
    float4 moonLight; // Illuminance above the air. w: lit share of its disc.
    float4 molecules; // Scattering at the sea, per kilometre. w: scale height in kilometres.
    float4 haze;      // Scattering at the sea, per kilometre. w: scale height.
    float4 hazeLoss;  // Extinction at the sea, per kilometre. w: how strongly it scatters forward.
    float4 ozone;     // Absorption at its densest, per kilometre. w: height of that place.
    float4 ground;    // Share of light that the ground returns. w: radius of the planet.
    float4 shell;     // Thickness of the air, half the thickness of the ozone, kilometres of the distance grid, unused.
    float4 stars[3];  // Rows that turn a direction to that of the star map. w: stars, glow of the night, milky way.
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
Air airAt(float h) {
    h=max(0.,h);
    float thin=exp(-h/sky.molecules.w), dust=exp(-h/sky.haze.w);
    float layer=max(0.,1.-abs(h-sky.ozone.w)/sky.shell.y);
    Air a;
    a.molecules=sky.molecules.rgb*thin;
    a.haze=sky.haze.rgb*dust;
    a.loss=a.molecules+sky.hazeLoss.rgb*dust+sky.ozone.rgb*layer;
    return a;
}
float phaseMolecules(float c) { return 3./(16.*SKY_PI)*(1.+c*c); }
float phaseHaze(float c,float g) {
    float k=1.+g*g-2.*g*c;
    return 3.*(1.-g*g)*(1.+c*c)/(8.*SKY_PI*(2.+g*g)*k*sqrt(max(1e-6,k)));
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

// The whole sky from one place. Finer near the horizon, where it changes most.
float2 viewPlace(float3 d,float h) {
    float down=acos(clamp(-skyHorizon(h),-1.,1.)), level=SKY_PI-down; // Angles from nadir and zenith to the horizon.
    float from=acos(clamp(d.y,-1.,1.));
    float v=from<level ? .5-.5*sqrt(max(0.,1.-from/level)) : .5+.5*sqrt(saturate((from-level)/down));
    return float2(atan2(d.z,d.x)/(2.*SKY_PI)+.5,v);
}
float3 viewRay(float2 uv,float h) {
    float down=acos(clamp(-skyHorizon(h),-1.,1.)), level=SKY_PI-down;
    float k=2.*uv.y-1.;
    float from=k<0. ? level*(1.-k*k) : level+down*k*k;
    float around=(uv.x-.5)*2.*SKY_PI;
    return float3(sin(from)*cos(around),cos(from),sin(from)*sin(around));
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
// Light as the tables hold it, in the colours of the scene. Called once, where light leaves the passes of the sky.
float3 skyColour(float3 light) { return light; }
#endif
