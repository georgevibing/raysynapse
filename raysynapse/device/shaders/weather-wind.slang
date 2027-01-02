#ifndef WEATHER_WIND
#define WEATHER_WIND
// Shared wind model, mirrored by raysynapse/render/weather-state.hpp. Change both together.

uint windMix(uint a) {
    a^=a>>16u; a*=0x7feb352du;
    a^=a>>15u; a*=0x846ca68bu;
    return a^(a>>16u);
}
float2 windCorner(int x,int y,int cells,uint seed) {
    x%=cells; y%=cells;
    uint h=windMix(uint(x<0?x+cells:x)*0x9e3779b9u+uint(y<0?y+cells:y)*0x85ebca6bu+seed);
    return float2(h&65535u,h>>16u)*(2./65535.)-1.;
}
float2 windNoise(float2 p,int cells,uint seed) {
    float2 cell=floor(p), f=p-cell, s=f*f*f*(f*(f*6.-15.)+10.);
    int x=int(cell.x), y=int(cell.y);
    return lerp(lerp(windCorner(x,y,cells,seed),windCorner(x+1,y,cells,seed),s.x),
                lerp(windCorner(x,y+1,cells,seed),windCorner(x+1,y+1,cells,seed),s.x),s.y);
}
// Gust at a place as a share of the mean speed, along the wind and across, for a gustiness of 1. `carried` is the drift
// of the air, wrapped at 2400 m.
float2 windGust(float2 place,float2 carried) {
    float2 p=place-carried;
    float2 n=1.8*windNoise(p/200.,12,269u)+1.25*windNoise(p/60.,40,93u)+.85*windNoise(p/20.,120,3u);
    return float2(n.x+.15*(n.x*n.x-1.),.6*n.y);
}
// The wind in metres a second toward world X and Z, where its mean is `mean`.
float2 windAt(float2 place,float2 carried,float2 mean,float gustiness) {
    float speed=length(mean);
    if(speed<=0.) return 0;
    float2 along=mean/speed, g=gustiness*windGust(place,carried);
    return speed*(along*max(.1,1.+g.x)+float2(-along.y,along.x)*g.y);
}
#endif
