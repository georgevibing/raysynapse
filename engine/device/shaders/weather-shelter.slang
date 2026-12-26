#ifndef WEATHER_SHELTER
#define WEATHER_SHELTER
// What keeps rain and snow away: the height of the first thing that falling drops meet around the camera. The map looks
// along their way, so with wind they blow in under a roof. It is part AIR_SHELTER of the fog volume. Its header, 8 elements:
//   0 middle of the map in metres, x and z, on the level below   1 that level's y, 1/width in 1/metres
//   2 metres toward x and z that a drop moves for each metre of fall   3 texels along a side, lowest height
//   4 metres between the lowest and the highest height, 0
// A texel is a height in 16 bits, four to an element. 0 stands for nothing at all.
static const uint SHELTER_HEADER=8u;

#ifndef SHELTER_MAP
#define SHELTER_MAP fogVolume
#endif

struct Shelter { float2 middle; float level, scale; float2 lean; uint across; float low, range; uint first; };
Shelter shelterRead(uint at) {
    Shelter s;
    s.middle=asfloat(SHELTER_MAP[at]);
    float2 b=asfloat(SHELTER_MAP[at+1u]);
    s.level=b.x; s.scale=b.y;
    s.lean=asfloat(SHELTER_MAP[at+2u]);
    uint2 d=SHELTER_MAP[at+3u];
    s.across=d.x; s.low=asfloat(d.y);
    s.range=asfloat(SHELTER_MAP[at+4u].x);
    s.first=at+SHELTER_HEADER;
    return s;
}
float shelterHeight(Shelter s,int2 xy) {
    uint2 c=uint2(clamp(xy,0,int(s.across)-1));
    uint i=c.x+s.across*c.y;
    uint2 pair=SHELTER_MAP[s.first+(i>>2u)];
    uint v=((i&2u)!=0u?pair.y:pair.x)>>((i&1u)*16u)&0xffffu;
    return v==0u?-1e9:s.low+s.range*float(v-1u)*(1./65534.);
}
// Where a point lies in the map, in texels.
float2 shelterPlace(Shelter s,float3 p) {
    return ((p.xz+s.lean*(p.y-s.level)-s.middle)*s.scale+.5)*float(s.across);
}
// 1 where rain and snow reach a point and 0 under something, for a single drop.
float shelterDrop(Shelter s,float3 p) {
    float2 q=shelterPlace(s,p);
    if(any(q<0.) || any(q>=float(s.across))) return 1.;
    return p.y>=shelterHeight(s,int2(q))-.02?1.:0.;
}
// The same for a surface. Wind stirs what falls, so the edge is wider the higher the roof above. `lift` metres keep a
// surface from sheltering itself.
float shelterOpen(Shelter s,float3 p,float lift) {
    float2 q=shelterPlace(s,p)-.5;
    float n=float(s.across), border=saturate(.125*min(min(q.x,q.y),min(n-1.-q.x,n-1.-q.y)));
    if(border<=0.) return 1.;
    float texels=s.scale*n, above=0.;
    // How high is what lies above, here and around?
    [unroll] for(uint k=0u;k<5u;++k) {
        float2 o=k==0u?float2(0.):float2(k<3u?1.:-1.,(k&1u)!=0u?1.:-1.)*texels*.6;
        above=max(above,min(20.,shelterHeight(s,int2(q+o+.5))-p.y-lift));
    }
    if(above<=0.) return 1.;
    float reach=max(1.,texels*(.18+.09*above)), sum=0.;
    [loop] for(uint i=0u;i<8u;++i) {
        float a=2.3999632*float(i)+.4;
        float2 at=q+float2(cos(a),sin(a))*(reach*sqrt((float(i)+.5)*.125)), f=at-floor(at);
        int2 c=int2(floor(at));
        float4 h=float4(shelterHeight(s,c),shelterHeight(s,c+int2(1,0)),shelterHeight(s,c+int2(0,1)),shelterHeight(s,c+1));
        float4 open=float4(p.y+lift>=h);
        sum+=lerp(lerp(open.x,open.y,f.x),lerp(open.z,open.w,f.x),f.y);
    }
    return lerp(1.,smoothstep(0.,1.,.125*sum),border);
}
#endif
