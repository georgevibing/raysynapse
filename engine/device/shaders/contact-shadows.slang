// SPDX-License-Identifier: MIT AND Apache-2.0
// Contact shadows, between the depth of a view and its colour. Each pixel looks along the way to the
// light for a surface in front of it. contact-shadows.hpp has the constants and the CPU twin.
//
// After "Screen Space Shadows" by Bend Studio (SIGGRAPH 2023), Copyright 2023 Sony Interactive
// Entertainment, Apache License 2.0. A group is one line of pixels that all look the same way, so each
// depth is read once for the whole line. This version is changed: it runs in one dispatch, takes
// the thickness of a surface from its distance in any projection, keeps the depth beside the shade and
// gives a pixel on two lines the lighter result, whichever line ends first.
struct ContactFrame {
    float4 light;  // Its pixel and depth value. w: 1 where the way leads to that pixel, -1 where it leads away.
    float4 depth;  // Value of an empty pixel, value at an endless distance, thickness as a share, thickness.
    uint4 layout;  // First word of the shade, width, height, number of fans.
    int4 fans[8];  // First cell across and down, cells across and down.
    float4 lamp;   // Slot of a lamp from 1, or 0. Pixels around it where nothing casts. Words for each pixel.
                   // w: how thick a surface can count, times the squared difference to an endless distance. 0: no end.
};
[[vk::binding(0,0)]] ConstantBuffer<ContactFrame> contact : register(b0);
#ifdef FOUR_SAMPLES
[[vk::binding(1,0)]] Texture2DMS<float> depthImage : register(t0);
float depthOf(int2 p) { return depthImage.Load(p,0); }
#else
[[vk::binding(1,0)]] Texture2D<float> depthImage : register(t0);
float depthOf(int2 p) { return depthImage.Load(int3(p,0)); }
#endif

#ifdef CLEAR
// No two threads write one word.
[[vk::binding(3,0)]] RWStructuredBuffer<uint> shade : register(u0);
[shader("compute")][numthreads(64,1,1)]
void contactPass(uint3 group:SV_GroupID,uint thread:SV_GroupIndex) {
    uint at=(group.y*256u+group.x)*64u+thread, pixels=contact.layout.y*contact.layout.z;
    if(at>=pixels*uint(contact.lamp.z)) return;
    uint depth=0u;
    // The sun writes the depth beside its shade. If the first light is a lamp, this does.
    [branch] if(contact.lamp.x>0. && at<pixels) depth=asuint(depthOf(int2(int(at%contact.layout.y),int(at/contact.layout.y))))&0xffffff00u;
    shade[contact.layout.x+at]=depth;
}
#else
[[vk::binding(3,0)]] RWStructuredBuffer<Atomic<uint>> shade : register(u0);
static const uint LINE=64u;    // contact-shadows.hpp, contactLine.
static const uint STEPS=60u;   // Pixels that each one looks along its line.
static const uint TOUCH=4u;    // The first of them darken alone. The others count in fours, against jagged edges.
static const uint FADE=8u;     // The last of them fade.
static const float CONTRAST=4.; // How soon a surface near the way counts as on it.
static const float EDGE=4.;    // Thicknesses between two pixels that are not one surface.

groupshared float line[2u*LINE];

bool within(int2 p) { return all(p>=0) && all(p<int2(contact.layout.yz)); }
float depthAt(int2 p) { return within(p)?depthOf(p):contact.depth.x; }
float farther() { return contact.depth.x<.5?-1.:1.; } // Reversed depth falls with the distance.
float thicknessAt(float z) {
    float far=abs(z-contact.depth.y), thick=far*contact.depth.z+contact.depth.w;
    return contact.lamp.w>0.?min(thick,far*far*contact.lamp.w):thick;
}

[shader("compute")][numthreads(64,1,1)]
void contactPass(uint3 group:SV_GroupID,uint thread:SV_GroupIndex) {
    // Which line this is. contact-shadows.hpp, contactLineAt.
    uint index=group.y*256u+group.x;
    int4 cells=int4(0,0,1,1);
    bool live=false;
    [loop] for(uint fan=0u;fan<contact.layout.w && !live;++fan) {
        cells=contact.fans[fan];
        uint lines=LINE*uint(cells.z*cells.w);
        live=index<lines;
        if(!live) index-=lines;
    }
    if(!live) index=0u;
    int cell=int(index/LINE);
    int2 far=(cells.xy+int2(cell%cells.z,cell/cells.z))*int(LINE), side=sign(far);
    bool level=abs(far.x+side.y)<abs(far.y-side.x);
    far+=(level?int2(side.y,0):int2(0,-side.x))*int(index%LINE);
    float2 centre=floor(contact.light.xy)+.5, rest=contact.light.xy-centre;
    bool wide=abs(far.x)>abs(far.y);
    float major=wide?float(far.x):float(far.y);
    float off=wide?rest.x:rest.y;
    if(major>0.) off=-off;
    float reach=abs(major)+off;
    float2 from=float2(far)+centre;
    float2 to=lerp(contact.light.xy,from,(reach-float(LINE))/reach);
    bool toward=contact.light.w>0.;
    // A line starts at its far end. Threads count along the way that its pixels look.
    uint k=toward?thread:thread^(LINE-1u);
    float2 pixel=lerp(from,to,float(k)/float(LINE)), on=toward?to-from:from-to;
    float distance=reach-float(k), way=toward?-1.:1.;

    float own=0.;
    [unroll] for(uint part=0u;part<2u;++part) {
        int2 at=int2(floor(pixel));
        float aside=frac(wide?pixel.y:pixel.x)-.5;
        int next=aside>0.?1:-1;
        float z=depthAt(at), beside=depthAt(at+(wide?int2(0,next):int2(next,0)));
        if(part==0u) own=z;
        // A line runs up to half a pixel beside the middle of its pixels. A caster counts as that much
        // farther off as the surface may fall away there, so a slanted face does not shade itself.
        // Where an object ends, the way may pass beside it. Such a pixel shades nothing: crests would
        // draw dots on the ground behind them.
        float gap=abs(z-beside);
        bool edge=gap>EDGE*thicknessAt(z);
        float left=distance+way*float(LINE*part);
        // All ways to the light are parallel in this space.
        // What stands right at a lamp is its own shade or bracket.
        bool casts=!edge && (part==0u||left>0.) && (contact.lamp.y<=0.||left>contact.lamp.y);
        line[part*LINE+thread]=casts?(z+farther()*gap-contact.light.z)/left:farther()*1e10;
        pixel+=on;
    }
    GroupMemoryBarrierWithGroupSync();

    int2 at=int2(floor(lerp(from,to,float(k)/float(LINE))));
    float thickness=thicknessAt(own);
    // Right beside the light the ways part too fast for so thin a surface.
    float scale=(contact.depth.z>0.?min((distance+way)*contact.depth.z,1.):1.)*distance/max(thickness,1e-30);
    // A caster counts in full from a quarter of the thickness in front of the way to seven quarters.
    float start=(own-contact.light.z)/distance*scale-farther();
    float touch=1.;
    float4 rows=1.;
    [unroll] for(uint i=0u;i<TOUCH;++i) touch=min(touch,abs(start-line[thread+1u+i]*scale));
    // Four at a time. A browser checks every index, also that of one number in a vector.
    [unroll] for(uint i=TOUCH;i<STEPS;i+=4u) {
        uint first=thread+1u+i;
        float4 next=float4(line[first],line[first+1u],line[first+2u],line[first+3u]);
        float4 fade=.75*max(float4(0,1,2,3)+float(i+1u+FADE)-float(STEPS),0.)/float(FADE+1u);
        rows=min(rows,abs(start-next*scale)+fade);
    }
    touch=saturate(touch*CONTRAST+1.-CONTRAST);
    rows=saturate(rows*CONTRAST+1.-CONTRAST);
    float lit=min(touch,dot(rows,.25));
    if(!live || distance<=0. || !within(at) || own==contact.depth.x) return;
    uint word=contact.layout.x+uint(at.y)*contact.layout.y+uint(at.x);
    if(contact.lamp.x<=0.) {
        shade[word].max((asuint(own)&0xffffff00u)|uint(round(lit*255.)));
        return;
    }
    // One to eight ones for no light to all of it. The lighter of two results is then their union, and four
    // lamps share a word. Zeros say that no line came by. The depth is there already.
    shade[word+contact.layout.y*contact.layout.z].or(((2u<<uint(round(lit*7.)))-1u)<<(8u*uint(contact.lamp.x)-8u));
}
#endif
