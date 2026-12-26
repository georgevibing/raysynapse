#ifndef WEATHER_AIR
#define WEATHER_AIR
// What rain, snow, dust and a layer of fog do to light on its way, per metre. The froxels of the volumetric fog and the
// far air of the open sky ask this one function, so both agree. Matches gpu::detail::WeatherAirFrame in weather.hpp. All
// zero is dry and clear air.
struct WeatherAirFrame {
    float4 layer; // Extinction of the fog, y of its top, 1 / the metres over which it thins, extinction of haze.
    float4 fall;  // Extinction of rain and of snow, then the metres from the eye between which it takes over from the streaks.
    float4 dust;  // Share that dust scatters, extinction.
    float4 more;  // y of the ground of the haze, 1 / its height, y from which it rains or snows, 0.
};
struct WeatherAir { float3 scatter; float loss, g; };

// `p` is a place in metres and `far` its distance from the eye.
WeatherAir weatherAir(WeatherAirFrame w,float3 p,float far) {
    float fog=w.layer.x/(1.+exp(clamp((p.y-w.layer.y)*w.layer.z,-40.,40.)));
    float haze=w.layer.w*exp(-max(0.,p.y-w.more.x)*w.more.y);
    float share=saturate((far-w.fall.z)/max(1e-3,w.fall.w-w.fall.z));
    share*=share*(3.-2.*share)*saturate(1.+.01*(w.more.z-p.y));
    float rain=w.fall.x*share, snow=w.fall.y*share;
    WeatherAir a;
    a.loss=fog+haze+rain+snow+w.dust.w;
    a.scatter=fog+.95*haze+rain+snow+w.dust.rgb*w.dust.w;
    // How strongly each sends light onward, in the share that it has.
    a.g=(.8*(fog+haze)+.75*rain+.5*snow+.7*w.dust.w)/max(1e-9,a.loss);
    return a;
}
#endif
