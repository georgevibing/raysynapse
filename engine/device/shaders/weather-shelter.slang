#ifndef WEATHER_SHELTER
#define WEATHER_SHELTER
// What keeps rain and snow away: the height of the first thing that falling drops meet around the camera. The map looks
// along their way, so with wind they blow in under a roof. It is part AIR_SHELTER of the fog volume. Its header, 8 elements:
//   0 middle of the map in metres, x and z, on the level below   1 that level's y, 1/width in 1/metres
//   2 metres toward x and z that a drop moves for each metre of fall   3 texels along a side, lowest height
//   4 metres between the lowest and the highest height, 0
// A texel is a height in 16 bits, four to an element. 0 stands for nothing at all. After them come 96 x 96 squares of a
// metre, two to an element: the lowest height on them and those around them, and the highest in the upper bits. Last comes
// for each texel the share that rain reaches on a level SHELTER_LEVEL above that lowest height, eight to an element.
static const uint SHELTER_HEADER=8u, SHELTER_SQUARE=8u;
static const float SHELTER_LEVEL=.4;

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
float shelterMetres(Shelter s,uint v) { return v==0u?-1e9:s.low+s.range*float(v-1u)*(1./65534.); }
float shelterHeight(Shelter s,int2 xy) {
    uint2 c=uint2(clamp(xy,0,int(s.across)-1));
    uint i=c.x+s.across*c.y;
    uint2 pair=SHELTER_MAP[s.first+(i>>2u)];
    return shelterMetres(s,((i&2u)!=0u?pair.y:pair.x)>>((i&1u)*16u)&0xffffu);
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
// The share of four texels that lie below a height, `soft` over some of it.
float shelterTap(Shelter s,float2 q,float y,float soft) {
    float2 f=q-floor(q);
    int2 c=int2(floor(q));
    float4 h=float4(shelterHeight(s,c),shelterHeight(s,c+int2(1,0)),shelterHeight(s,c+int2(0,1)),shelterHeight(s,c+1));
    float4 open=saturate((y-h)*soft+.5);
    return lerp(lerp(open.x,open.y,f.x),lerp(open.z,open.w,f.x),f.y);
}
float shelterMask(Shelter s,float2 q) {
    float2 f=q-floor(q);
    float4 v;
    [unroll] for(uint k=0u;k<4u;++k) {
        uint2 c=uint2(clamp(int2(floor(q))+int2(k&1u,k>>1u),0,int(s.across)-1));
        uint i=c.x+s.across*c.y, n=s.across/SHELTER_SQUARE;
        uint2 pair=SHELTER_MAP[s.first+s.across*s.across/4u+n*n/2u+(i>>3u)];
        v[k]=float((((i&4u)!=0u?pair.y:pair.x)>>(8u*(i&3u)))&255u)*(1./255.);
    }
    return lerp(lerp(v.x,v.y,f.x),lerp(v.z,v.w,f.x),f.y);
}
// The same for a surface. Wind stirs what falls, so the edge is wider the higher the roof above, up to a metre. `lift`
// metres keep a surface from sheltering itself, and `face` is the way that it looks.
float shelterOpen(Shelter s,float3 p,float lift,float3 face) {
    float2 q=shelterPlace(s,p)-.5;
    float n=float(s.across), border=saturate(.125*min(min(q.x,q.y),min(n-1.-q.x,n-1.-q.y)));
    if(border<=0.) return 1.;
    // Most places have nothing above, or nothing but a roof.
    uint2 square=uint2(q+.5)/SHELTER_SQUARE;
    uint i=square.x+s.across/SHELTER_SQUARE*square.y;
    uint2 pair=SHELTER_MAP[s.first+s.across*s.across/4u+(i>>1u)];
    uint both=(i&1u)!=0u?pair.y:pair.x;
    float above=shelterMetres(s,both>>16u)-p.y-lift;
    if(above<=0.) return 1.;
    float low=shelterMetres(s,both&0xffffu);
    if(low>p.y+lift) return 1.-border;
    if(face.y>.5 && p.y-low<SHELTER_LEVEL+.05) return lerp(1.,shelterMask(s,q),border);
    // Down a wall the edge is a level line, and further out is higher up. It is wet from there on, over some centimetres.
    float reach=clamp(s.scale*n*(.18+.09*above),1.,7.), sum=0.;
    [branch] if(abs(face.y)<.5) sum=shelterTap(s,q+face.xz*(.4*reach),p.y+lift,4.);
    else {
        // Browsers count the turns of a loop on Metal, which costs more than what is in this one.
        [unroll] for(uint k=0u;k<8u;++k) {
            float a=2.3999632*float(k)+.4;
            sum+=shelterTap(s,q+float2(cos(a),sin(a))*(reach*sqrt((float(k)+.5)*.125)),p.y+lift,1e4)*.125;
        }
    }
    return lerp(1.,smoothstep(0.,1.,sum),border);
}
// How many metres the side of something lies below its top: what lies on the top hangs over the edge. A large number
// where the map does not tell. `face` is the way that the side looks.
float shelterEdge(Shelter s,float3 p,float3 face) {
    float2 q=shelterPlace(s,p-face*.09);
    if(any(q<0.) || any(q>=float(s.across))) return 1e3;
    float top=shelterHeight(s,int2(q)), below=top-p.y;
    if(below<-.05 || below>.2) return 1e3;
    // A wall that the map sees aslant rises with every step inward, or to both sides next to a corner. A top does not.
    float3 inward=p-face*.22, along=float3(-face.z,0.,face.x)*.14;
    float3 rises=abs(float3(shelterHeight(s,int2(shelterPlace(s,inward))),shelterHeight(s,int2(shelterPlace(s,inward+along))),
                            shelterHeight(s,int2(shelterPlace(s,inward-along))))-top);
    return rises.x<.03 && min(rises.y,rises.z)<.03?max(0.,below):1e3;
}
#endif
