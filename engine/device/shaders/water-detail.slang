// Stateless procedural detail, usable in compute or fragment programs.
float2 waveTurn(float2 v) {return float2(.8*v.x+.6*v.y,-.6*v.x+.8*v.y);}
uint waveMix(uint a) {
    a^=a>>16;
    a*=0x7feb352du;
    a^=a>>15;
    a*=0x846ca68bu;
    return a^(a>>16);
}
uint waveKey(int2 p) {return uint(p.x)*0x9e3779b9u+uint(p.y)*0x85ebca6bu;}
float2 waveRand(int2 p) {
    uint a=waveMix(waveKey(p));
    return float2(a&65535u,a>>16)*(1./65536.);
}
// Smooth value noise in [-1,1]. Integer lattice hashing keeps both APIs
// stable even several kilometres from the eye.
float waveNoise(float2 p) {
    int2 cell=int2(floor(p));
    float2 f=frac(p);
    float2 w=f*f*(3.-2.*f);
    uint k=waveKey(cell);
    float4 v=float4(waveMix(k),waveMix(k+0x9e3779b9u),
                    waveMix(k+0x85ebca6bu),waveMix(k+0x24234424u));
    float2 pair=lerp(v.xz,v.yw,w.x);
    return lerp(pair.x,pair.y,w.y)*(2./4294967296.)-1.;
}
float waveFractal(float2 p) {
    float f=waveNoise(p);
    p=waveTurn(p)*2.09;
    f+=.52*waveNoise(p);
    p=waveTurn(p)*2.15;
    return f+.27*waveNoise(p)+.14*waveNoise(waveTurn(p)*2.03);
}
// Smooth three-dimensional turbulence for wet volumes. Adjacent slices
// have unrelated offsets. Interpolate through the third dimension to keep
// a vertical jet from inheriting the same pattern throughout its height.
float waveEddy(float3 p) {
    float z=frac(p.z);
    float2 step=float2(53,127);
    float2 q=p.xy+floor(p.z)*step;
    return lerp(waveNoise(q),waveNoise(q+step),z*z*(3.-2.*z));
}

// Analytic derivative of a wave packet, with the unresolved slope energy
// returned for specular integration instead of aliasing the normal.
float3 waveSlopes(float2 p,float footprint,float2 elongation,float time,float2 breeze,
                  float strength,float seed,float frequency) {
    float2 pos=p+float2(0.,seed);
    float warp=waveNoise(.91*pos+float2(.17,.28)*time);
    pos+=float2(.09,.062)*warp;
    float2 g=0.;
    float variance=0.;
    float k=13.;
    float amp=.048;
    float2 dir=float2(.6,.8);
    float speed=length(breeze);
    float2 upwind=-breeze/max(.001,speed);
    float steer=smoothstep(0.,8.,speed);
    float bearing=speed>.001?atan2(upwind.x,upwind.y)*steer:0.;
    float2 orientation=float2(sin(bearing),cos(bearing));
    amp*=1.+.42*steer;
    [unroll] for(int j=0;j<12;++j) {
        float2 wind=float2(dir.x,abs(dir.y));
        // Phase increases with time, so propagation is opposite to k.
        wind=float2(orientation.y*wind.x+orientation.x*wind.y,
                    orientation.y*wind.y-orientation.x*wind.x);
        float dispersion=sqrt(9.81*k+.000074*k*k*k);
        float packet=waveNoise(waveTurn(p)*(.19*k)+float2(.19,.42)*time*dispersion);
        float angle=k*dot(pos,wind)+time*dispersion+float(j)*27.12+packet*2.7;
        // Account for phase modulation and the temporal bandwidth of
        // the requested playback rate as well as the spatial footprint.
        float across=dot(wind,elongation);
        float bandwidth=max(footprint*k*sqrt(1.+across*across),dispersion/frequency);
        float attenuation=1.-smoothstep(.83,3.55,bandwidth);
        float s=cos(angle+sin(angle)*.34);
        g+=wind*(amp*s*attenuation);
        variance+=.25*amp*amp*(1.-attenuation*attenuation);
        dir=float2(-.612*dir.x+.791*dir.y,-.791*dir.x-.612*dir.y);
        k*=1.415;
        amp*=.888;
    }
    return float3(g*strength,variance*strength*strength);
}

// Gap between the two nearest bubble sites. Unlike a thresholded noise
// field, the borders continue through junctions and enclose clear windows.
float waveCells(float2 p) {
    int2 cell=int2(floor(p));
    float2 f=frac(p);
    float first=9.,second=9.;
    [unroll] for(int i=0;i<9;++i) {
        int2 off=int2(i%3-1,i/3-1);
        float2 delta=float2(off)+.08+.84*waveRand(cell+off)-f;
        float d=dot(delta,delta);
        second=min(second,max(first,d));
        first=min(first,d);
    }
    return sqrt(second)-sqrt(first);
}
