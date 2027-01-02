#ifndef WEATHER_SHELTER
#define WEATHER_SHELTER
// Shelter from rain and snow: a height map of the first surface that falling drops meet around the camera. It is
// projected along their path, so with wind they reach below a roof. It is part AIR_SHELTER of the fog volume. Its
// header, 8 elements:
//   0 middle of the map in metres, x and z, on the level below   1 that level's y, 1/width in 1/metres
//   2 metres toward x and z that a drop moves for each metre of fall   3 texels along a side, lowest height
//   4 metres between the lowest and the highest height, 0
// A texel is a height in 16 bits, four to an element. 0 stands for nothing at all. After them come 96 x 96 squares of a
// metre, two to an element: the lowest height on them and those around them, and the highest in the upper bits. Last comes
// for each texel the share that rain reaches on a level SHELTER_LEVEL above that lowest height, eight to an element.
// Behind all that lies FLASH_SHADE, the shade of a bolt of lightning, which holds only while one shines. See flashOpen.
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
// 1 where rain and snow reach a point and 0 under a cover, for a single drop.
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
// Two codes of heights around a texel, see above.
uint shelterAround(Shelter s,uint2 texel) {
    uint2 square=texel/SHELTER_SQUARE;
    uint i=square.x+s.across/SHELTER_SQUARE*square.y;
    uint2 pair=SHELTER_MAP[s.first+s.across*s.across/4u+(i>>1u)];
    return (i&1u)!=0u?pair.y:pair.x;
}
// For ground at height y.
float shelterMask(Shelter s,float2 q,float y) {
    float2 f=q-floor(q);
    uint2 own=uint2(q+.5)/SHELTER_SQUARE;
    float4 v;
    [unroll] for(uint k=0u;k<4u;++k) {
        uint2 c=uint2(clamp(int2(floor(q))+int2(k&1u,k>>1u),0,int(s.across)-1));
        // The next square may hold its share for another height: for lower ground, where this ground itself counts as a
        // roof, or for the top of a roof above. Blending either would draw a line along the border.
        [branch] if(any(c/SHELTER_SQUARE!=own)) {
            float higher=y-shelterMetres(s,shelterAround(s,c)&0xffffu);
            if(higher>=SHELTER_LEVEL+.05 || higher<-.1) c=clamp(c,own*SHELTER_SQUARE,own*SHELTER_SQUARE+SHELTER_SQUARE-1u);
        }
        uint i=c.x+s.across*c.y, n=s.across/SHELTER_SQUARE;
        uint2 pair=SHELTER_MAP[s.first+s.across*s.across/4u+n*n/2u+(i>>3u)];
        v[k]=float((((i&4u)!=0u?pair.y:pair.x)>>(8u*(i&3u)))&255u)*(1./255.);
    }
    return lerp(lerp(v.x,v.y,f.x),lerp(v.z,v.w,f.x),f.y);
}
// 1 for a house or a roof, 0 for low objects such as a box or a bench. `above`: metres over SHELTER_LEVEL.
float shelterTall(float above) { return saturate(2.*above-2.5); }
// Wetness of the ground where a share of its surroundings within `reach` metres is open and the cover is low. Rain wets
// it up to the foot of a low object, and drops spread from its edge. So the middle of the transition lies 9 centimetres
// inside the edge of the cover, which avoids a dry outline around every object.
float shelterFoot(float open,float reach) { return smoothstep(.5-.114/reach,.5,open); }
// The same for a surface. The transition is wider with more wind and a higher roof, up to two metres. `lift` metres
// avoid self-shelter, and `face` is the normal.
float shelterOpen(Shelter s,float3 p,float lift,float3 face) {
    float2 q=shelterPlace(s,p)-.5;
    float n=float(s.across), border=saturate(.125*min(min(q.x,q.y),min(n-1.-q.x,n-1.-q.y)));
    if(border<=0.) return 1.;
    // Most places have nothing above, or only a roof.
    uint both=shelterAround(s,uint2(q+.5));
    float above=shelterMetres(s,both>>16u)-p.y-lift;
    if(above<=0.) return 1.;
    float low=shelterMetres(s,both&0xffffu);
    if(low>p.y+lift) return 1.-border;
    if(face.y>.5 && p.y-low<SHELTER_LEVEL+.05) return lerp(1.,shelterMask(s,q,p.y),border);
    // On a wall the edge is a level line, and the offset outward is an offset upward. It is wet from there on, over
    // some centimetres.
    float reach=clamp(s.scale*n*(.2+.12*above)*(1.+2.*length(s.lean)),1.,7.), sum=0.;
    [branch] if(abs(face.y)<.5) sum=shelterTap(s,q+face.xz*(.4*reach),p.y+lift,4.);
    else {
        // Unrolled, because browsers add a counter to every loop on Metal, which costs more than the body of this one.
        [unroll] for(uint k=0u;k<8u;++k) {
            float a=2.3999632*float(k)+.4;
            sum+=shelterTap(s,q+float2(cos(a),sin(a))*(reach*sqrt((float(k)+.5)*.125)),p.y+lift,1e4)*.125;
        }
    }
    float all=smoothstep(0.,1.,sum);
    if(face.y>=.5) all=lerp(shelterFoot(sum,reach/(s.scale*n)),all,shelterTall(above));
    return lerp(1.,all,border);
}

// Visible part of the channel of a bolt from a place, from its upper end down. csShade fills the map in the frames of a
// flash.
// Its header, 6 elements:
//   0 the way toward the channel   1 middle of the map in metres   2 lowest height and metres between it and the highest
//   3 the height of the eye        4 how steep a line from here rises to the upper end of the channel, and to a quarter of
//                                    the way up   5 the same for the lower end
// Then 192 x 192 texels of half a metre, whose rows point toward the channel. An element has a texel and the one behind it
// on that way: in 16 bits the height below which nothing of the channel is seen, and how much higher three quarters and all
// of it are, as the root of a share of 64 metres in 8 bits each.
static const uint FLASH_SHADE=225800u, SHADE_ACROSS=192u, SHADE_HEADER=6u; // detail::shadeAt.
float3 shadeEdges(uint v,float range) {
    float2 more=float2(uint2(v>>16u,v>>24u)&255u);
    return float3(float(v&65535u)*(range/65535.),more*more*(64./65025.));
}
float flashOpen(uint at,float3 p) {
    float2 way=asfloat(SHELTER_MAP[at]), q=p.xz-asfloat(SHELTER_MAP[at+1u]), low=asfloat(SHELTER_MAP[at+2u]);
    q=2.*float2(dot(q,way),dot(q,float2(-way.y,way.x)))+(.5*float(SHADE_ACROSS)-.5);
    float border=saturate(.25*min(min(q.x,q.y),float(SHADE_ACROSS-1u)-max(q.x,q.y)));
    if(border<=0.) return 1.;
    uint2 c=uint2(q); float2 f=q-float2(c);
    uint i=at+SHADE_HEADER+SHADE_ACROSS*c.x+c.y; uint2 u=SHELTER_MAP[i], w=SHELTER_MAP[i+1u];
    float3 e=lerp(lerp(shadeEdges(u.x,low.y),shadeEdges(u.y,low.y),f.x),lerp(shadeEdges(w.x,low.y),shadeEdges(w.y,low.y),f.x),f.y);
    float y=p.y-low.x-e.x;
    return lerp(1.,.75*saturate(y/max(.1,e.y))+.25*saturate((y-e.y)/max(.1,e.z-e.y)),border);
}
#endif
