// Read the pyramid that depth-pyramid.slang builds. Include after `frame`, which holds its mips and the screen,
// and after `pyramid`.

// The farthest depth in a rectangle of the picture, given in pixels. Reversed depth is stored unchanged and any other
// one negated, so a larger value is nearer. A rectangle outside the picture counts as far away.
float farthestIn(float2 lo,float2 hi) {
    if(any(hi<=0) || any(lo>=frame.screen.xy)) return -3e38;
    uint2 last=frame.mips[0].yz-1;
    uint2 from=min(uint2(max(lo,0))>>1,last),to=min(uint2(max(hi,0))>>1,last);
    uint span=max(to.x-from.x,to.y-from.y),level=0;
    [loop] while((span>>level)>2 && level<15 && frame.mips[level+1].y!=0) ++level;
    from>>=level; to>>=level;
    float farthest=3e38;
    uint4 mip=frame.mips[level];
    [loop] for(uint y=from.y;y<=to.y;++y)
        [loop] for(uint x=from.x;x<=to.x;++x) farthest=min(farthest,pyramid[mip.x+y*mip.y+x]);
    return farthest;
}
