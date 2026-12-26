#ifndef WEATHER_AIR
#define WEATHER_AIR
// What rain, snow, dust and a layer of fog do to light on its way, per metre. The froxels of the volumetric fog ask
// weatherAir at a place. Beyond them, or without them, weatherDepths adds it up along a straight line in closed form, so
// that no slice is too coarse for a thin layer. Matches gpu::detail::WeatherAirFrame in weather.hpp. All zero is dry and
// clear air.
struct WeatherAirFrame {
    float4 layer; // Extinction of the fog, y of its top, 1 / the metres over which it thins, extinction of haze.
    float4 fall;  // Extinction of rain and of snow, then the metres from the eye between which it takes over from the streaks.
    float4 dust;  // Share that dust scatters, extinction.
    float4 more;  // y of the ground of haze and dust, 1 / their height, y from which it rains or snows, metres along the
                  // view before which the froxels hold all of this.
};
struct WeatherAir { float3 scatter; float loss, g; };
// How strongly fog and haze, rain, snow and dust send light onward.
static const float4 WEATHER_FORWARD=float4(.8,.75,.5,.7);

// `p` is a place in metres and `far` its distance from the eye.
WeatherAir weatherAir(WeatherAirFrame w,float3 p,float away) {
    float fog=w.layer.x/(1.+exp(clamp((p.y-w.layer.y)*w.layer.z,-40.,40.)));
    float low=exp(-max(0.,p.y-w.more.x)*w.more.y), haze=w.layer.w*low, dust=w.dust.w*low;
    float share=saturate((away-w.fall.z)/max(1e-3,w.fall.w-w.fall.z));
    share*=share*(3.-2.*share)*(p.y<w.more.z?1.:0.);
    float rain=w.fall.x*share, snow=w.fall.y*share;
    WeatherAir a;
    a.loss=fog+haze+rain+snow+dust;
    a.scatter=fog+.95*haze+rain+snow+w.dust.rgb*dust;
    a.g=dot(WEATHER_FORWARD,float4(fog+haze,rain,snow,dust))/max(1e-9,a.loss); // By the share that each has.
    return a;
}

// The mean of 1/(1+exp(u)) and of exp(-max(0,v)) while both run from their first value to their second.
float weatherSoft(float u) { return u<-30.?-u:u>30.?0.:log(1.+exp(-u)); }
float weatherLayer(float a,float b) { return abs(b-a)>.02?(weatherSoft(a)-weatherSoft(b))/(b-a):1./(1.+exp(clamp(.5*(a+b),-40.,40.))); }
float weatherThin(float v) { return v<0.?v:1.-exp(-v); }
float weatherLow(float a,float b) { return abs(b-a)>.02?(weatherThin(b)-weatherThin(a))/(b-a):exp(-max(0.,.5*(a+b))); }
// Metres of rain between the eye and a distance.
float weatherFall(float2 takes,float t) {
    float wide=max(1e-3,takes.y-takes.x), u=(t-takes.x)/wide;
    return u<=0.?0.:u<1.?wide*u*u*u*(1.-.5*u):wide*(u-.5);
}
// The optical depth of fog with haze, of rain, of snow and of dust between two distances in metres along a line that
// starts at height y and rises by `slope` in each metre.
float4 weatherDepths(WeatherAirFrame w,float y,float slope,float from,float to) {
    float a=y+slope*from, b=y+slope*to, run=to-from;
    float low=0., fog=0.;
    [branch] if(w.layer.w+w.dust.w>0.) low=weatherLow((a-w.more.x)*w.more.y,(b-w.more.x)*w.more.y)*run;
    [branch] if(w.layer.x>0.) fog=w.layer.x*run*weatherLayer((a-w.layer.y)*w.layer.z,(b-w.layer.y)*w.layer.z);
    // It rains below the clouds.
    float cross=abs(slope)>1e-6?(w.more.z-y)/slope:((y<w.more.z)==(slope>=0.)?1e9:-1e9);
    float2 wet=slope>=0.?float2(from,min(to,cross)):float2(max(from,cross),to);
    float falls=wet.y>wet.x?weatherFall(w.fall.zw,wet.y)-weatherFall(w.fall.zw,wet.x):0.;
    return float4(fog+w.layer.w*low,w.fall.x*falls,w.fall.y*falls,w.dust.w*low);
}
#endif
